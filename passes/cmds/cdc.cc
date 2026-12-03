/*
 *  yosys -- Yosys Open SYnthesis Suite
 *
 *  Copyright (C) 2026  sv-yosys contributors
 *
 *  Permission to use, copy, modify, and/or distribute this software for any
 *  purpose with or without fee is hereby granted, provided that the above
 *  copyright notice and this permission notice appear in all copies.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 *  WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 *  MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 *  ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 *  WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 *  ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 *  OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 */
//
// cdc -- structural clock-domain crossing analysis
//
// Infers clock domains from FF clock pins, propagates domain tags through
// combinatorial logic to a fixpoint, and classifies FF input crossings:
// two-flop synchronizers (OK), Gray-coded buses (OK), bare bits and buses
// (ERROR), synchronized buses (WARNING), and asynchronous resets from
// foreign domains (WARNING when the deassertion is not synchronized in
// the destination domain, OK when it is).
//
// Clock networks are analyzed per domain: generated clocks (register
// dividers, gated clocks, clock muxes) are traced back to their parent
// domain(s), a clock family (ultimate root) is derived so crossings
// between related domains downgrade to OK same-clock-family, and the
// gating structure is classified: latch-held enables are OK (ICG),
// register-held enables are a runt-pulse WARNING, and asynchronous or
// unheld enables are an ERROR (combinatorial gating glitch).
//
// The design must be process-free: run 'proc' before this pass.

#include "kernel/yosys.h"
#include "kernel/sigtools.h"
#include "kernel/ff.h"
#include "kernel/log_help.h"
#include "passes/cmds/sdc_constraints.h"
#include "libs/json11/json11.hpp"

#include "kernel/satgen.h"

USING_YOSYS_NAMESPACE
PRIVATE_NAMESPACE_BEGIN

struct CdcFinding {
	std::string severity;
	std::string cls;
	std::string src;
	std::string dst;
	std::string bit;
	std::string cell;
	std::string module;
	std::string obligation = "";	// qd: name of the $assert a driver must prove
};

struct Crossing {
	int dst;
	std::set<int> srcs;
	std::string bit;
	// sigmap'd crossing net: the destination-FF D bit, seen through a
	// destination-side synchronous-reset mux (srst_strip)
	SigBit dbit;
	std::string cell;
	bool synced;
	// the capturing flop and its Q bit; nullptr / -1 for a control-pin
	// crossing (ce/srst), which has no D bit
	Cell *ffcell = nullptr;
	int qidx = -1;
	// synchronized crossings only: the first (metastable) stage's Q also
	// feeds something other than the second stage; the crossing D bit is
	// combinational logic rather than a launch flop's Q
	bool fanout = false;
	bool comb = false;
};

struct CdcAnalyzer
{
	Module *module;
	SigMap sigmap;

	// clock bit -> domain id, with parallel name tables
	dict<SigBit, int> clk_domains;
	std::vector<std::string> domain_names;
	std::vector<SigBit> domain_clks;

	// resolved bit -> domains present on the logic driving it
	std::map<SigBit, std::set<int>> domains;
	// resolved output bit -> (driving cell, index within the output port)
	dict<SigBit, std::pair<Cell *, int>> drivers;
	// resolved input bit -> cells reading it
	dict<SigBit, pool<Cell *>> consumers;
	// resolved bits of the module's output ports: the SigMap
	// representative of a net need not be the port wire itself
	pool<SigBit> out_port_bits;

	std::vector<CdcFinding> findings;
	int num_crossing_nets = 0;
	// bounded searches that gave up (their fallback is the conservative
	// answer: not held / not a clock path / not Gray); reported per module
	int bound_hits = 0;
	// primary inputs met in the last FIFO-read enable cone (assumed dst-domain)
	pool<SigBit> qd_en_inputs;

	CdcAnalyzer(Module *module) : module(module), sigmap(module) { }

	// ---- qualified data (qd, 2026-11-24) ------------------------------
	bool want_obligations = false;
	bool want_reset_quiet = false;
	struct QdObligation {
		std::string name;
		SigBit clk;
		bool pol_clk;
		SigBit en;
		bool en_inv;
		SigSpec src;
		// fifo (2026-11-30): src is the output of a read multiplexer over
		// source-domain storage flops, selected by destination-domain flops
		bool cone = false;
		int sd = -1, dd = -1;
		bool has_arst = false, pol_arst = false;
		SigBit arst;
		bool dropped = false;
	};
	std::vector<QdObligation> qd_obligs;
	std::map<std::tuple<Cell *, SigBit, bool>, int> qd_index;
	int qd_count = 0;
	// pulse loss (2026-12-02): hold obligations of pulse-launch synchronizers
	struct HoldObligation {
		std::string name;
		SigBit src, s1;
	};
	std::vector<HoldObligation> hold_obligs;
	int hold_count = 0;

	// capture flop bit c holds its value unless an enable is set:
	// $dffe-style CE, or D = $mux with the flop's own Q on one input.
	// src = the data bit captured; it must be a launch flop's Q in a
	// foreign domain (logic in front of the capture is not qualified data)
	bool qd_split(const Crossing &c, SigBit &en, bool &en_inv, SigSpec &srcs, bool &cone)
	{
		cone = false;
		srcs = SigSpec();
		SigBit src;
		if (c.ffcell == nullptr)
			return false;
		FfData ff(nullptr, c.ffcell);
		if (c.qidx < 0 || c.qidx >= GetSize(ff.sig_q))
			return false;
		SigBit q = sigmap(ff.sig_q[c.qidx]);
		SigBit d = c.dbit;
		if (ff.has_ce) {
			if (GetSize(ff.sig_ce) != 1)
				return false;
			en = sigmap(ff.sig_ce[0]);
			en_inv = !ff.pol_ce;
			src = d;
		} else {
			auto dit = drivers.find(d);
			if (dit == drivers.end() || dit->second.first->type != ID($mux))
				return false;
			Cell *m = dit->second.first;
			int k = dit->second.second;
			SigSpec a = sigmap(m->getPort(ID::A)), b = sigmap(m->getPort(ID::B));
			SigSpec sel = sigmap(m->getPort(ID::S));
			if (GetSize(sel) != 1 || k >= GetSize(a))
				return false;
			en = sel[0];
			if (a[k] == q) {
				en_inv = false;
				src = b[k];
			} else if (b[k] == q) {
				en_inv = true;
				src = a[k];
			} else
				return false;
		}
		auto sit = drivers.find(src);
		if (!src.wire || sit == drivers.end() || GetSize(c.srcs) != 1)
			return false;
		if (sit->second.first->is_builtin_ff()) {
			int sd = ff_domain(sit->second.first);
			srcs = src;
			return sd >= 0 && c.srcs.count(sd);
		}
		// FIFO read (fifo, 2026-11-30): the captured word is a read
		// multiplexer over storage flops of the one source domain,
		// addressed by destination-domain flops
		if (qd_read_mux(src, *c.srcs.begin(), c.dst)) {
			srcs = src;
			cone = true;
			return true;
		}
		// FIFO read through consumer logic (cdc7, 2026-12-01): the captured
		// bit is destination-side logic (acc + word, err | (word != exp),
		// first-word-fall-through compare) over read-multiplexer outputs
		if (!qd_consumer(src, *c.srcs.begin(), c.dst, srcs))
			return false;
		cone = true;
		return true;
	}

	// Backward walk from a captured bit through combinational consumer
	// logic, stopping at every net that is a FIFO read multiplexer output
	// (qd_read_mux); the other leaves must be destination-domain flops or
	// constants.  A port, an undriven net, a source-domain or foreign flop
	// outside a read multiplexer, a latch, a memory or a submodule
	// disqualifies.  The obligation is then stated on the multiplexer
	// output bits (`muxes`), not on the consumer's output: the consumer
	// need not be injective ($ne, $or, masks), so its output can stay
	// stable while the word it reads changes.
	bool qd_consumer(SigBit out, int sd, int dd, SigSpec &muxes)
	{
		pool<SigBit> seen, found;
		std::vector<SigBit> work;
		work.push_back(out);
		seen.insert(out);
		while (!work.empty()) {
			if (GetSize(seen) > 4096) {
				bound_hits++;
				return false;
			}
			SigBit b = work.back();
			work.pop_back();
			if (!b.wire)
				continue;
			if (b.wire->port_input)
				return false;
			auto dit = drivers.find(b);
			if (dit == drivers.end())
				return false;
			Cell *drv = dit->second.first;
			if (drv->is_builtin_ff()) {
				if (drv->type.in(ID($dl), ID($dlatch)) || ff_domain(drv) != dd)
					return false;
				continue;
			}
			if (drv->is_mem_cell() || !drv->type.begins_with("$") ||
					drv->type.in(ID($anyseq), ID($anyconst), ID($allseq), ID($allconst)) ||
					(module->design && module->design->module(drv->type) != nullptr))
				return false;
			if (b != out && qd_read_mux(b, sd, dd)) {
				found.insert(b);
				continue;
			}
			for (auto &conn : drv->connections())
				if (drv->input(conn.first))
					for (auto ib : sigmap(conn.second))
						if (ib.wire && seen.insert(ib).second)
							work.push_back(ib);
		}
		if (found.empty())
			return false;
		std::vector<SigBit> fv(found.begin(), found.end());
		std::sort(fv.begin(), fv.end());
		for (auto fb : fv)
			muxes.append(fb);
		return true;
	}

	// Backward walk from a captured bit with a role per net: DATA nets may
	// pass only through multiplexer data inputs ($mux/$pmux A/B, $bmux and
	// $shiftx A, $pos) and must end at flops of source domain sd (or
	// constants); SELECT nets (mux selects, $shiftx B, and anything in
	// their cone) may use any combinational cell and must end at flops of
	// destination domain dd (or constants).  A port, an undriven net, a
	// latch, a memory cell, a submodule, or a flop of any other domain in
	// either role disqualifies.  At least one mux and one storage flop.
	bool qd_read_mux(SigBit out, int sd, int dd)
	{
		pool<std::pair<SigBit, int>> seen;
		std::vector<std::pair<SigBit, int>> work;
		bool any_src = false, any_mux = false;
		work.push_back(std::make_pair(out, 0));
		seen.insert(std::make_pair(out, 0));
		auto push = [&](const SigSpec &sig, int role) {
			for (auto ib : sigmap(sig))
				if (ib.wire && seen.insert(std::make_pair(ib, role)).second)
					work.push_back(std::make_pair(ib, role));
		};
		while (!work.empty()) {
			if (GetSize(seen) > 4096) {
				bound_hits++;
				return false;
			}
			SigBit b = work.back().first;
			int role = work.back().second;
			work.pop_back();
			if (!b.wire)
				continue;
			if (b.wire->port_input)
				return false;
			auto dit = drivers.find(b);
			if (dit == drivers.end())
				return false;
			Cell *drv = dit->second.first;
			if (drv->is_builtin_ff()) {
				int fd = ff_domain(drv);
				if (fd < 0 || drv->type.in(ID($dl), ID($dlatch)))
					return false;
				if (role == 0) {
					if (fd != sd)
						return false;
					any_src = true;
				} else if (fd != dd)
					return false;
				continue;
			}
			if (drv->is_mem_cell() || (module->design && module->design->module(drv->type) != nullptr))
				return false;
			if (role == 1) {
				for (auto &conn : drv->connections())
					if (drv->input(conn.first))
						push(conn.second, 1);
				continue;
			}
			if (drv->type.in(ID($mux), ID($pmux))) {
				push(drv->getPort(ID::A), 0);
				push(drv->getPort(ID::B), 0);
				push(drv->getPort(ID::S), 1);
				any_mux = true;
			} else if (drv->type == ID($bmux)) {
				push(drv->getPort(ID::A), 0);
				push(drv->getPort(ID::S), 1);
				any_mux = true;
			} else if (drv->type == ID($shiftx)) {
				push(drv->getPort(ID::A), 0);
				push(drv->getPort(ID::B), 1);
				any_mux = true;
			} else if (drv->type == ID($pos))
				push(drv->getPort(ID::A), 0);
			else
				return false;
		}
		return any_src && any_mux;
	}

	// the enable's backward cone (through comb logic, bounded) may contain
	// only destination-domain flops and constants, and must contain a
	// synchronizer output (chain stage >= 2) from the data's source domain;
	// a port, an undriven net or a foreign flop disqualifies
	// ff_depth > 0 (FIFO reads only): the cone may also pass through up to
	// ff_depth levels of destination-domain flops (a registered empty flag
	// computed from a synchronized pointer); every flop on the way must be
	// of the destination domain, so a raw foreign pointer still disqualifies;
	// a primary input there is ASSUMED to be launched by the destination
	// clock (recorded in qd_en_inputs, reported as a warning): the proof
	// leaves it free, so only the input's own metastability is assumed away
	bool qd_enable_ok(SigBit en, int d_ff, const pool<SigBit> &sync_outs, int ff_depth = 0)
	{
		pool<SigBit> seen;
		std::vector<SigBit> work;
		dict<SigBit, int> depth;
		bool found = false;
		qd_en_inputs.clear();
		if (!en.wire)
			return false;
		work.push_back(en);
		seen.insert(en);
		depth[en] = ff_depth;
		while (!work.empty()) {
			if (GetSize(seen) > (ff_depth > 0 ? 4096 : 256)) {
				bound_hits++;
				return false;
			}
			SigBit b = work.back();
			work.pop_back();
			int dep = depth.at(b, 0);
			if (!b.wire)
				continue;
			if (b.wire->port_input) {
				if (ff_depth == 0)
					return false;
				qd_en_inputs.insert(b);
				continue;
			}
			auto dit = drivers.find(b);
			if (dit == drivers.end())
				return false;
			Cell *drv = dit->second.first;
			if (drv->is_builtin_ff()) {
				if (drv->type.in(ID($dl), ID($dlatch)) || ff_domain(drv) != d_ff)
					return false;
				if (sync_outs.count(b))
					found = true;
				else if (dep > 0) {
					FfData f(nullptr, drv);
					if (f.has_aload || f.has_sr)
						return false;
					SigSpec next = f.sig_d;
					if (f.has_ce)
						next.append(f.sig_ce);
					if (f.has_srst)
						next.append(f.sig_srst);
					for (auto ib : sigmap(next))
						if (ib.wire && (seen.insert(ib).second || depth.at(ib, 0) < dep - 1)) {
							depth[ib] = dep - 1;
							work.push_back(ib);
						}
				}
				continue;
			}
			if (drv->is_mem_cell() || (module->design && module->design->module(drv->type) != nullptr))
				return false;
			for (auto &conn : drv->connections()) {
				if (!drv->input(conn.first))
					continue;
				for (auto ib : sigmap(conn.second))
					if (ib.wire && (seen.insert(ib).second || depth.at(ib, 0) < dep)) {
						depth[ib] = dep;
						work.push_back(ib);
					}
			}
		}
		return found;
	}

	// a copy of the combinational cells `cells` whose inputs read `leaf`
	// in place of the named leaf bits; returns `out` in the copy
	SigSpec qd_clone(const SigSpec &out, const pool<Cell *> &cells, const dict<SigBit, SigBit> &leaf)
	{
		dict<SigBit, SigBit> omap;
		std::vector<std::pair<Cell *, Cell *>> pairs;
		for (Cell *c : cells) {
			Cell *n = module->addCell(NEW_ID, c->type);
			n->parameters = c->parameters;
			for (auto &conn : c->connections())
				if (c->output(conn.first)) {
					Wire *w = module->addWire(NEW_ID, GetSize(conn.second));
					n->setPort(conn.first, w);
					SigSpec os = sigmap(conn.second);
					for (int k = 0; k < GetSize(os); k++)
						if (os[k].wire)
							omap[os[k]] = SigBit(w, k);
				}
			pairs.push_back(std::make_pair(c, n));
		}
		auto map = [&](const SigSpec &sig) {
			SigSpec r;
			for (auto b : sigmap(sig)) {
				auto it = leaf.find(b);
				if (it != leaf.end()) {
					r.append(it->second);
					continue;
				}
				auto jt = omap.find(b);
				r.append(jt != omap.end() ? jt->second : b);
			}
			return r;
		};
		for (auto &p : pairs)
			for (auto &conn : p.first->connections())
				if (p.first->input(conn.first))
					p.second->setPort(conn.first, map(conn.second));
		return map(out);
	}

	void qd_emit()
	{
		// FIFO read cones, computed while `drivers` is still current
		struct QdCone {
			pool<Cell *> cells;
			dict<SigBit, bool> leaf_src;	// flop Q leaf -> source domain?
		};
		std::vector<QdCone> cones(GetSize(qd_obligs));
		for (int i = 0; i < GetSize(qd_obligs); i++) {
			auto &o = qd_obligs[i];
			if (!o.cone || o.dropped)
				continue;
			pool<SigBit> seen;
			std::vector<SigBit> work;
			for (auto b : sigmap(o.src))
				if (b.wire && seen.insert(b).second)
					work.push_back(b);
			while (!work.empty()) {
				SigBit b = work.back();
				work.pop_back();
				auto dit = drivers.find(b);
				if (dit == drivers.end())
					continue;
				Cell *drv = dit->second.first;
				if (drv->is_builtin_ff()) {
					cones[i].leaf_src[b] = ff_domain(drv) == o.sd;
					continue;
				}
				if (!cones[i].cells.insert(drv).second)
					continue;
				for (auto &conn : drv->connections())
					if (drv->input(conn.first))
						for (auto ib : sigmap(conn.second))
							if (ib.wire && seen.insert(ib).second)
								work.push_back(ib);
			}
		}
		// reset quiescence (2026-11-24, -reset-quiet): every primary input
		// that drives an async or sync flop reset is cut off and tied to its
		// inactive level, and the flops it resets start at their reset value
		// (the design came out of reset and is never reset again).  The driver proves with resets free first; only
		// when that fails does it prove this variant, so a failure that needs
		// a reset mid-transfer is reported as its own finding (reset-abort).
		// A structural tie, not an $assume: ic3 proves the tied model in
		// seconds where the assumed one timed out.
		// power-on reset (2026-11-30): with or without -reset-quiet, the
		// flops a primary-input reset resets start at their reset value
		// (the design is reset at power-up); the free proof keeps the
		// resets themselves free.  Before, those flops started at zero
		// (ic3 -init-zero), not in their reset state: a FIFO whose two
		// domains share one reset failed from that unreachable start
		// (empty flag low with equal pointers) and was reported as
		// reset-abort.
		dict<SigBit, SigBit> repl;	// primary reset input -> its inactive constant
		if (!qd_obligs.empty() || !hold_obligs.empty()) {
			std::map<SigBit, bool> resets;	// bit -> active polarity
			for (auto cell : module->cells()) {
				if (!cell->is_builtin_ff())
					continue;
				FfData f(nullptr, cell);
				if (f.has_arst && GetSize(f.sig_arst) == 1)
					resets.emplace(sigmap(f.sig_arst[0]), f.pol_arst);
				if (f.has_srst && GetSize(f.sig_srst) == 1)
					resets.emplace(sigmap(f.sig_srst[0]), f.pol_srst);
			}
			for (auto &r : resets) {
				if (!r.first.wire || !r.first.wire->port_input)
					continue;
				repl[r.first] = r.second ? State::S0 : State::S1;	// inactive level
				if (want_reset_quiet)
					log("  reset %s tied inactive, its flops start at their reset value (-reset-quiet)\n", log_signal(r.first));
				else
					log("  reset %s left free, its flops start at their reset value\n", log_signal(r.first));
			}
			// the flops these resets reset start in their reset state
			if (!repl.empty()) {
				FfInitVals initvals(&sigmap, module);
				for (auto cell : module->cells().to_vector()) {
					if (!cell->is_builtin_ff())
						continue;
					FfData f(&initvals, cell);
					if (f.has_arst && GetSize(f.sig_arst) == 1 && repl.count(sigmap(f.sig_arst[0])))
						f.val_init = f.val_arst;
					else if (f.has_srst && GetSize(f.sig_srst) == 1 && repl.count(sigmap(f.sig_srst[0])))
						f.val_init = f.val_srst;
					else
						continue;
					f.emit();
				}
			}
			if (want_reset_quiet && !repl.empty())
				for (auto cell : module->cells()) {
					std::vector<std::pair<IdString, SigSpec>> upd;
					for (auto &conn : cell->connections()) {
						if (!cell->input(conn.first))
							continue;
						SigSpec sig = conn.second;
						bool changed = false;
						for (auto &b : sig) {
							auto it = repl.find(sigmap(b));
							if (it != repl.end()) { b = it->second; changed = true; }
						}
						if (changed)
							upd.emplace_back(conn.first, sig);
					}
					for (auto &u : upd)
						cell->setPort(u.first, u.second);
				}
		}
		for (int oi = 0; oi < GetSize(qd_obligs); oi++) {
			auto &o = qd_obligs[oi];
			if (o.dropped)
				continue;
			auto ff = [&](SigSpec d) {
				Wire *w = module->addWire(NEW_ID, GetSize(d));
				w->attributes[ID::init] = Const(State::S0, GetSize(d));
				module->addFf(NEW_ID, d, w);
				return SigSpec(w);
			};
			SigSpec clk_q = ff(o.clk);
			SigSpec en = o.en_inv ? module->Not(NEW_ID, o.en) : SigSpec(o.en);
			SigSpec en_q = ff(en);
			// the capture at edge step t takes the D value of step t-1;
			// the word must not change in the window t-2..t.  For a FIFO
			// read the multiplexer is evaluated three times under the
			// address of step t-1 (the address itself changes at the
			// capturing edge), with the storage flops at t, t-1 and t-2.
			SigSpec cur = o.src, d1, d2;
			if (!o.cone) {
				d1 = ff(o.src);
				d2 = ff(d1);
			} else {
				dict<SigBit, SigBit> m0, m1, m2;
				for (auto &l : cones[oi].leaf_src) {
					SigBit q1 = ff(l.first)[0];
					if (l.second) {
						SigBit q2 = ff(q1)[0];
						m1[l.first] = q1;
						m2[l.first] = q2;
					} else {
						m0[l.first] = q1;
						m1[l.first] = q1;
						m2[l.first] = q1;
					}
				}
				cur = qd_clone(o.src, cones[oi].cells, m0);
				d1 = qd_clone(o.src, cones[oi].cells, m1);
				d2 = qd_clone(o.src, cones[oi].cells, m2);
			}
			SigSpec warm1 = ff(State::S1), warm2 = ff(warm1);
			SigSpec edge = o.pol_clk ?
					module->And(NEW_ID, o.clk, module->Not(NEW_ID, clk_q)) :
					module->And(NEW_ID, module->Not(NEW_ID, o.clk), clk_q);
			SigSpec ev = module->And(NEW_ID, module->And(NEW_ID, edge, en_q), warm2);
			if (o.has_arst) {
				// Q at step t is the reset value when the reset is active at
				// t or t-1 (clk2fflogic samples it): nothing is captured
				SigBit ar = o.arst;
				if (want_reset_quiet && repl.count(ar))
					ar = repl.at(ar);
				SigSpec act = o.pol_arst ? SigSpec(ar) : module->Not(NEW_ID, ar);
				SigSpec act_q = ff(act);
				ev = module->And(NEW_ID, ev, module->Not(NEW_ID, module->Or(NEW_ID, act, act_q)));
			}
			SigSpec ok = module->And(NEW_ID, module->Eq(NEW_ID, cur, d1), module->Eq(NEW_ID, d1, d2));
			SigSpec a = module->Or(NEW_ID, module->Not(NEW_ID, ev), ok);
			Cell *as = module->addAssert(RTLIL::escape_id(o.name), a, State::S1);
			as->set_bool_attribute(ID(cdc_obligation));
			log("  added obligation %s (%d data bits%s)\n", o.name.c_str(), GetSize(o.src),
					o.cone ? stringf(", FIFO read mux of %d cells", GetSize(cones[oi].cells)).c_str() : "");
		}
		// pulse hold: whenever the launch flop changes (any step of the
		// interleaved model), stage 1 already holds its previous level,
		// i.e. every level the source launched was sampled before it was
		// replaced.  On free clocks this proves only for a closed-loop
		// protocol (the launch level is held until an acknowledge returns).
		for (auto &h : hold_obligs) {
			Wire *pw = module->addWire(NEW_ID);
			pw->attributes[ID::init] = Const(State::S0, 1);
			module->addFf(NEW_ID, h.src, pw);
			Wire *ww = module->addWire(NEW_ID);
			ww->attributes[ID::init] = Const(State::S0, 1);
			module->addFf(NEW_ID, State::S1, ww);
			SigSpec changed = module->Xor(NEW_ID, h.src, pw);
			SigSpec ev = module->And(NEW_ID, changed, ww);
			SigSpec ok = module->Eq(NEW_ID, h.s1, pw);
			SigSpec a = module->Or(NEW_ID, module->Not(NEW_ID, ev), ok);
			Cell *as = module->addAssert(RTLIL::escape_id(h.name), a, State::S1);
			as->set_bool_attribute(ID(cdc_obligation));
			log("  added obligation %s (pulse hold, %s -> %s)\n", h.name.c_str(), log_signal(h.src), log_signal(h.s1));
		}
	}

	// The launch flop Q bit `q` (driven by `ffc`) carries a one-cycle pulse:
	// it can be 1, and it is never 1 in two consecutive cycles of its clock.
	// Two frames: every flop is free at frame 1; at frame 2 the flops of the
	// launch domain whose D cones feed q's next-state logic take their
	// frame-1 next state (other flops stay free, async-reset flops make
	// SatGen refuse: no claim).  `q` high at frame 2 with its D high at
	// frame 2 must be UNSAT.
	bool one_cycle_pulse(Cell *ffc, SigBit q)
	{
		int dom = ff_domain(ffc);
		pool<Cell *> comb, ffs;
		auto cone = [&](Cell *f, int depth, auto &&self) -> bool {
			if (!ffs.insert(f).second)
				return true;
			std::vector<SigBit> work;
			pool<SigBit> seen;
			FfData ff(nullptr, f);
			for (auto &conn : f->connections())
				if (f->input(conn.first) && conn.first != ID::CLK)
					for (auto b : sigmap(conn.second))
						if (b.wire && seen.insert(b).second)
							work.push_back(b);
			while (!work.empty()) {
				SigBit b = work.back();
				work.pop_back();
				auto dit = drivers.find(b);
				if (dit == drivers.end())
					continue;
				Cell *drv = dit->second.first;
				if (drv->is_builtin_ff()) {
					if (depth > 0 && ff_domain(drv) == dom && !self(drv, depth - 1, self))
						return false;
					continue;
				}
				if (!drv->known() || drv->type.in(ID($dl), ID($dlatch)) || is_formal(drv))
					return false;
				if (!comb.insert(drv).second)
					continue;
				if (GetSize(comb) > 2000) {
					bound_hits++;
					return false;
				}
				for (auto &conn : drv->connections())
					if (drv->input(conn.first))
						for (auto ib : sigmap(conn.second))
							if (ib.wire && seen.insert(ib).second)
								work.push_back(ib);
			}
			return true;
		};
		if (!cone(ffc, 1, cone))
			return false;
		ezSatPtr ez;
		SatGen satgen(ez.get(), &sigmap);
		for (Cell *c : comb)
			if (!satgen.importCell(c, 1) || !satgen.importCell(c, 2))
				return false;
		for (Cell *f : ffs)
			if (!satgen.importCell(f, 2))
				return false;
		FfData lf(nullptr, ffc);
		SigSpec qs = sigmap(lf.sig_q);
		int idx = -1;
		for (int i = 0; i < GetSize(qs); i++)
			if (qs[i] == q)
				idx = i;
		if (idx < 0 || idx >= GetSize(lf.sig_d))
			return false;
		if (lf.has_arst || lf.has_aload || lf.has_sr)
			return false;
		int q2 = satgen.importSigBit(q, 2);
		// the flop's next state at frame 2, not its raw D: a $dffe holds
		// Q while its enable is low (a toggle `if (ev) q <= ~q` has D = ~Q)
		int nx = satgen.importSigBit(sigmap(lf.sig_d[idx]), 2);
		int en = ez->CONST_TRUE;
		if (lf.has_ce) {
			en = satgen.importSigBit(sigmap(lf.sig_ce[0]), 2);
			if (!lf.pol_ce)
				en = ez->NOT(en);
		}
		if (lf.has_srst) {
			State rv = lf.val_srst[idx];
			if (rv != State::S0 && rv != State::S1)
				return false;
			int sr = satgen.importSigBit(sigmap(lf.sig_srst[0]), 2);
			if (!lf.pol_srst)
				sr = ez->NOT(sr);
			int rvl = rv == State::S1 ? ez->CONST_TRUE : ez->CONST_FALSE;
			if (lf.has_ce && lf.ce_over_srst)
				nx = ez->ITE(en, ez->ITE(sr, rvl, nx), q2);
			else
				nx = ez->ITE(sr, rvl, ez->ITE(en, nx, q2));
		} else
			nx = ez->ITE(en, nx, q2);
		if (!ez->solve(q2))
			return false;	// never high: a constant, not a pulse
		return !ez->solve(ez->AND(q2, nx));
	}

	// the finding of a synchronizer that stands alone: OK, unless its launch
	// flop provably carries a one-cycle pulse, which a slower destination
	// clock never samples (pulse loss; the hold obligation can clear it)
	void lone_sync(const Crossing &c)
	{
		auto dit = drivers.find(c.dbit);
		if (dit != drivers.end() && dit->second.first->is_builtin_ff() && FfData(nullptr, dit->second.first).has_clk &&
				one_cycle_pulse(dit->second.first, c.dbit)) {
			std::string oblig;
			if (want_obligations) {
				FfData sf(nullptr, c.ffcell);
				HoldObligation h;
				h.name = stringf("cdc_hold_%d", hold_count++);
				h.src = c.dbit;
				h.s1 = sigmap(sf.sig_q[c.qidx]);
				hold_obligs.push_back(h);
				oblig = h.name;
			}
			findings.push_back({"WARNING", "pulse-launch", join_domains(c.srcs),
					domain_names[c.dst], c.bit, c.cell, "", oblig});
			return;
		}
		findings.push_back({"OK", "synchronizer-2ff", join_domains(c.srcs),
				domain_names[c.dst], c.bit, c.cell});
	}

	static bool is_formal(Cell *cell)
	{
		return cell->type.in(ID($assert), ID($assume), ID($check), ID($cover));
	}

	std::string bit_name(SigBit bit)
	{
		if (!bit.wire)
			return "<const>";
		std::string name = bit.wire->name.unescape();
		if (bit.wire->width == 1)
			return name;
		return stringf("%s[%d]", name.c_str(), bit.offset);
	}

	std::set<int> bit_domains(SigBit bit)
	{
		auto it = domains.find(bit);
		if (it == domains.end())
			return std::set<int>();
		return it->second;
	}

	std::string join_domains(const std::set<int> &doms)
	{
		std::string s;
		for (int d : doms) {
			if (!s.empty())
				s += ",";
			s += d >= 0 && d < GetSize(domain_names) ? domain_names[d] : "?";
		}
		return s;
	}

	int ff_domain(Cell *cell)
	{
		FfData ff(nullptr, cell);
		if (!ff.has_clk || ff.sig_clk.size() != 1)
			return -1;
		SigBit clkbit = sigmap(ff.sig_clk[0]);
		auto it = clk_domains.find(clkbit);
		if (it == clk_domains.end())
			return -1;
		return it->second;
	}

	void build_maps()
	{
		for (auto wire : module->wires())
			if (wire->port_output)
				for (auto bit : sigmap(wire))
					if (bit.wire)
						out_port_bits.insert(bit);
		for (auto cell : module->cells()) {
			if (is_formal(cell))
				continue;
			for (auto &conn : cell->connections()) {
				bool input = cell->input(conn.first);
				bool output = cell->output(conn.first);
				if (!input && !output)
					continue;
				SigSpec sig = sigmap(conn.second);
				for (int i = 0; i < GetSize(sig); i++) {
					SigBit bit = sig[i];
					if (!bit.wire)
						continue;
					if (input)
						consumers[bit].insert(cell);
					if (output && !input)
						drivers[bit] = std::make_pair(cell, i);
				}
			}
		}
	}

	void infer_domains()
	{
		for (auto cell : module->cells()) {
			if (!cell->is_builtin_ff())
				continue;
			FfData ff(nullptr, cell);
			if (!ff.has_clk || ff.sig_clk.size() != 1)
				continue;
			SigBit clkbit = sigmap(ff.sig_clk[0]);
			auto it = clk_domains.find(clkbit);
			int dom;
			if (it != clk_domains.end()) {
				dom = it->second;
			} else {
				dom = GetSize(domain_names);
				clk_domains[clkbit] = dom;
				domain_names.push_back(clkbit.wire ? clkbit.wire->name.unescape() : "<const>");
				domain_clks.push_back(clkbit);
			}
			for (auto bit : sigmap(ff.sig_q))
				if (bit.wire)
					domains[bit].insert(dom);
		}
	}

	// Worklist fixpoint: a combinatorial output bit takes the union of the
	// domains of the cell's input bits; repeat until no set grows anymore.
	void propagate()
	{
		std::vector<SigBit> work;
		work.reserve(drivers.size());
		for (auto &it : drivers)
			work.push_back(it.first);

		while (!work.empty()) {
			SigBit bit = work.back();
			work.pop_back();

			auto drit = drivers.find(bit);
			if (drit == drivers.end())
				continue;
			Cell *drv = drit->second.first;
			if (drv->is_builtin_ff())
				continue;

			std::set<int> u;
			for (auto &conn : drv->connections()) {
				if (!drv->input(conn.first))
					continue;
				for (auto inbit : sigmap(conn.second)) {
					if (!inbit.wire)
						continue;
					auto dit = domains.find(inbit);
					if (dit != domains.end())
						u.insert(dit->second.begin(), dit->second.end());
				}
			}

			std::set<int> &cur = domains[bit];
			bool changed = false;
			for (int dom : u) {
				if (!cur.count(dom)) {
					cur.insert(dom);
					changed = true;
				}
			}
			if (!changed)
				continue;

			auto cit = consumers.find(bit);
			if (cit == consumers.end())
				continue;
			for (Cell *cell : cit->second) {
				for (auto &conn : cell->connections()) {
					if (!cell->output(conn.first))
						continue;
					for (auto obit : sigmap(conn.second))
						if (obit.wire)
							work.push_back(obit);
				}
			}
		}
	}

	// ---------------- clock network analysis ----------------
	//
	// infer_domains() keys a domain by the exact clock bit at FF clock
	// pins, so generated clocks (dividers, gated clocks, clock muxes)
	// each became their own unrelated root domain -- a divide-by-2 clock
	// was treated as fully asynchronous to the clock it divides.  This
	// pass walks each domain's clock net back through the driver graph to
	// find the parent domain(s) it derives from, derives a family (root
	// domain) for same-family crossing softening, and classifies the
	// gating structure (glitch hazard vs latch-based ICG vs register
	// divider).

	std::vector<int> domain_parent;	// immediate parent domain, -1 = root
	std::vector<int> domain_family;	// ultimate root domain id

	static bool is_gate_cell(Cell *cell)
	{
		return cell->type.in(ID($and), ID($nand), ID($or), ID($nor),
				ID($xor), ID($xnor), ID($not), ID($mux));
	}

	int family_of(int d)
	{
		if (domain_family.empty())
			return d;
		return domain_family[d];
	}

	// Does the backward cone of `bit` contain a holding element (FF or
	// latch)?  An enable that passes through a register or latch cannot
	// change while the parent clock is active; a bare comb enable can,
	// which is what makes combinatorial clock ANDing glitch-prone.
	bool cone_has_hold(SigBit bit, bool &has_latch, int depth = 0, Cell **latch_out = nullptr)
	{
		pool<SigBit> seen;
		std::vector<SigBit> work;
		work.push_back(bit);
		seen.insert(bit);
		while (!work.empty()) {
			if (depth >= 64) {
				bound_hits++;
				break;
			}
			SigBit b = work.back();
			work.pop_back();
			depth++;
			auto dit = drivers.find(b);
			if (dit == drivers.end())
				continue;
			Cell *drv = dit->second.first;
			// NB: is_builtin_ff() is TRUE for latches too ($dl/$dlatch
			// share the FF framework), so the latch check must come
			// first
			if (drv->type.in(ID($dl), ID($dlatch))) {
				has_latch = true;
				if (latch_out)
					*latch_out = drv;
				return true;
			}
			if (drv->is_builtin_ff())
				return true;
			for (auto &conn : drv->connections()) {
				if (!drv->input(conn.first))
					continue;
				for (auto inbit : sigmap(conn.second))
					if (inbit.wire && seen.insert(inbit).second)
						work.push_back(inbit);
			}
		}
		return false;
	}

	// bounded backward search: does the cone of `bit` contain any domain
	// clock bit?  Distinguishes cascaded clock gates (clk & a) & b -- 'a'
	// continues the clock path -- from data enables (clk & f(...)), whose
	// cone must instead be checked for holding elements.
	bool reaches_clock(SigBit bit)
	{
		pool<SigBit> seen;
		std::vector<SigBit> work;
		work.push_back(bit);
		seen.insert(bit);
		int steps = 0;
		while (!work.empty()) {
			if (steps >= 256) {
				bound_hits++;
				break;
			}
			SigBit b = work.back();
			work.pop_back();
			steps++;
			if (clk_domains.count(b))
				return true;
			auto dit = drivers.find(b);
			if (dit == drivers.end())
				continue;
			Cell *drv = dit->second.first;
			if (drv->is_builtin_ff() || drv->type.in(ID($dl), ID($dlatch)))
				continue;	// data register: cone continues, clocks don't
			for (auto &conn : drv->connections()) {
				if (!drv->input(conn.first))
					continue;
				for (auto inbit : sigmap(conn.second))
					if (inbit.wire && seen.insert(inbit).second)
						work.push_back(inbit);
			}
		}
		return false;
	}

	// Walk one domain's clock net backwards.  Domain-clock input bits of
	// path cells are parent candidates; port inputs that look like clocks
	// (name contains "clk"/"clock") are external parents; every other
	// non-constant input is an enable bit whose cone must hold for
	// glitch-free gating.  Returns parents (deduped); fills path_cells,
	// enbits, and ext_parent.
	void analyze_clock(int d, std::set<int> &parents, pool<Cell *> &path_cells,
			pool<SigBit> &enbits, bool &ext_parent, bool &ambiguous)
	{
		auto looks_like_clock = [&](SigBit bit) {
			std::string n = bit.wire->name.unescape();
			std::string lo;
			for (char ch : n)
				lo += tolower((unsigned char)ch);
			return lo.find("clk") != std::string::npos ||
					lo.find("clock") != std::string::npos;
		};
		pool<SigBit> seen;
		std::vector<SigBit> work;
		SigBit root = domain_clks[d];
		work.push_back(root);
		seen.insert(root);
		while (!work.empty()) {
			SigBit bit = work.back();
			work.pop_back();
			auto dit = drivers.find(bit);
			if (dit == drivers.end())
				continue;	// port input or undriven: a root
			Cell *drv = dit->second.first;
			if (drv->is_builtin_ff() || drv->type.in(ID($dl), ID($dlatch))) {
				// register/latch-generated clock (divider, gated-FF):
				// the clock parent is the register's own clock domain.
				if (drv->is_builtin_ff()) {
					int p = ff_domain(drv);
					if (p >= 0 && p != d)
						parents.insert(p);
				}
				continue;
			}
			if (!is_gate_cell(drv))
				continue;	// unrelated logic driving the net: stop
			path_cells.insert(drv);
			int ext_cands = 0;
			for (auto &conn : drv->connections()) {
				if (!drv->input(conn.first))
					continue;
				for (auto inbit : sigmap(conn.second)) {
					if (!inbit.wire)
						continue;
					auto cit = clk_domains.find(inbit);
					if (cit != clk_domains.end()) {
						if (cit->second != d)
							parents.insert(cit->second);
						continue;
					}
					if (inbit.wire->port_input && looks_like_clock(inbit)) {
						// a top-level clock port this gate derives from
						// (by NAME: two such operands of one gate cannot
						// be told apart, which the caller reports)
						ext_parent = true;
						if (++ext_cands > 1)
							ambiguous = true;
						continue;
					}
					if (!seen.count(inbit) && reaches_clock(inbit))
						work.push_back(inbit);
					else
						enbits.insert(inbit);
				}
			}
		}
	}

	void analyze_clock_network()
	{
		int ndom = GetSize(domain_names);
		domain_parent.assign(ndom, -1);

		// ---- pass 1: parents and gate classification ------------------
		std::vector<std::string> gate_cls(ndom), gate_sev(ndom), gate_cell(ndom, "");
		for (int d = 0; d < ndom; d++) {
			std::set<int> parents;
			pool<Cell *> path_cells;
			pool<SigBit> enbits;
			bool ext_parent = false, ambiguous = false;
			analyze_clock(d, parents, path_cells, enbits, ext_parent, ambiguous);
			if (parents.empty() && !ext_parent)
				continue;	// a genuine root (port/undriven clock)
			// (c) a clock mux (several parents) belongs to no parent's
			// family: it is asynchronous to every one of them
			if (GetSize(parents) == 1)
				domain_parent[d] = *parents.begin();
			std::string parent_names;
			for (int p : parents) {
				if (!parent_names.empty())
					parent_names += ",";
				parent_names += domain_names[p];
			}
			if (ext_parent) {
				if (!parent_names.empty())
					parent_names += ",";
				parent_names += "(external)";
			}
			std::string clkname = bit_name(domain_clks[d]);
			std::string cellname;
			if (!path_cells.empty()) {
				std::vector<Cell *> sorted(path_cells.begin(), path_cells.end());
				std::sort(sorted.begin(), sorted.end(), [](Cell *a, Cell *b) { return a->name < b->name; });
				cellname = sorted.front()->name.unescape();
			} else {
				// register-generated: name the generating register
				auto dit = drivers.find(domain_clks[d]);
				cellname = dit != drivers.end() ? dit->second.first->name.unescape() : clkname;
			}
			if (parents.size() > 1) {
				// clock mux: asynchronous to every parent; the select
				// line is checked like any other enable below
				gate_sev[d] = "WARNING";
				gate_cls[d] = "clock-mux";
			}
			if (enbits.empty()) {
				if (gate_cls[d].empty()) {
					gate_sev[d] = "OK";
					gate_cls[d] = "generated-clock";
				}
			} else {
				bool any_glitch = false, any_reg = false, all_latch = true;
				for (SigBit en : enbits) {
					bool has_latch = false;
					Cell *latch = nullptr;
					bool hold = cone_has_hold(en, has_latch, 0, &latch);
					// enable not generated in (one of) the parent
					// domain(s): it can change asynchronously w.r.t.
					// the gate it feeds -> glitch, held or not
					bool foreign = false;
					for (int ed : bit_domains(en))
						if (!parents.count(ed))
							foreign = true;
					// a latch-held enable (ICG): the latch output carries
					// no domain, so judge the enable by the latch's D
					// input; a D with no known domain is not evidence of
					// safety (CV-2 cg_foreign_en, 2026-11-23)
					if (latch && latch->hasPort(ID::D)) {
						bool known = false;
						for (auto db : sigmap(latch->getPort(ID::D))) {
							if (!db.wire)
								continue;
							for (int ed : bit_domains(db)) {
								known = true;
								if (!parents.count(ed))
									foreign = true;
							}
						}
						if (!known)
							ambiguous = true;
					}
					if (foreign || !hold)
						any_glitch = true;
					else if (!has_latch)
						any_reg = true;
					all_latch = all_latch && has_latch;
				}
				if (any_glitch) {
					gate_sev[d] = "ERROR";
					gate_cls[d] = "clock-gating-glitch";
				} else if (any_reg) {
					gate_sev[d] = "WARNING";
					gate_cls[d] = "clock-gate-reg";
				} else if (all_latch) {
					gate_sev[d] = "OK";
					gate_cls[d] = "clock-gate-icg";
				}
			}
			if (ambiguous && gate_sev[d] != "ERROR") {
				gate_sev[d] = "WARNING";
				gate_cls[d] = "clock-gating-ambiguous";
			}
			if (!gate_cls[d].empty())
				findings.push_back({gate_sev[d], gate_cls[d], parent_names,
						domain_names[d], clkname, cellname});
		}

		// ---- pass 2: family = ultimate root (multi-parent domains are
		// their own family: a clock mux is asynchronous to everything)
		domain_family.assign(ndom, -1);
		for (int d = 0; d < ndom; d++) {
			std::vector<int> path;
			int cur = d;
			while (domain_parent[cur] >= 0 && domain_family[cur] < 0) {
				path.push_back(cur);
				cur = domain_parent[cur];
				if (GetSize(path) > ndom)
					break;	// parent cycle: treat cur as a root
			}
			int root = domain_family[cur] >= 0 ? domain_family[cur] : cur;
			for (int x : path)
				domain_family[x] = root;
			domain_family[d] = root;
		}
	}

	// ---------------- reset deassert classification ----------------
	//
	// An async reset ASSERTED from a foreign domain is safe (that is what
	// async-reset flops are for); the hazard is DEASSERTION skew and
	// recovery-time violations, which is why resets are synchronized in
	// the destination domain.  v1 warned for every foreign/external
	// async reset; here we recognize the canonical pattern: a chain of
	// >=2 same-domain single-bit FFs, all async-reset by one raw reset R,
	// head D tied to 1 (assert value released one clock after deassert),
	// each later stage D = previous stage Q.  Chain members are reported
	// OK reset-sync-stage; flops whose reset net is a chain tail's Q are
	// OK reset-sync-deassert; everything else keeps the v1 WARNING.

	// canonical raw reset behind an async-reset net: walk back through
	// inverters ($not / $xor-1) only; stops at FF Q, port, or logic.
	SigBit arst_base(SigBit bit)
	{
		pool<SigBit> seen;
		while (seen.insert(bit).second) {
			auto dit = drivers.find(bit);
			if (dit == drivers.end())
				break;
			Cell *drv = dit->second.first;
			int yidx = dit->second.second;
			SigBit nxt;
			if (drv->type == ID($not)) {
				SigSpec a = sigmap(drv->getPort(ID::A));
				if (yidx < 0 || yidx >= GetSize(a))
					break;
				nxt = a[yidx];
			} else if (drv->type == ID($xor)) {
				SigSpec a = sigmap(drv->getPort(ID::A));
				SigSpec b = sigmap(drv->getPort(ID::B));
				if (yidx < 0 || yidx >= GetSize(a) || yidx >= GetSize(b))
					break;
				if (a[yidx].wire == nullptr && a[yidx].data == RTLIL::S1)
					nxt = b[yidx];
				else if (b[yidx].wire == nullptr && b[yidx].data == RTLIL::S1)
					nxt = a[yidx];
				else
					break;
			} else
				break;
			bit = sigmap(nxt);
		}
		return bit;
	}

	// lazily-computed per-(domain, base-reset) synchronizer table:
	// stage_members = cells belonging to a >=2 chain; tail_qs = Q bits of
	// chain tails (the nets it is safe to fan a reset tree out from)
	dict<std::pair<int, SigBit>, std::pair<pool<Cell *>, pool<SigBit>>> reset_chains;
	bool reset_chains_built = false;

	// D tied to one constant 0/1 bit: returns it, else Sx
	RTLIL::State d_const(SigSpec sig)
	{
		sig = sigmap(sig);
		if (GetSize(sig) != 1 || sig[0].wire || (sig[0].data != RTLIL::S0 && sig[0].data != RTLIL::S1))
			return RTLIL::Sx;
		return sig[0].data;
	}

	void build_reset_chains()
	{
		reset_chains_built = true;
		// index single-bit async-reset FFs by (domain, base reset)
		dict<std::pair<int, SigBit>, pool<Cell *>> by_base;
		for (auto cell : module->cells()) {
			if (!cell->is_builtin_ff())
				continue;
			FfData ff(nullptr, cell);
			if (!ff.has_clk || ff.width != 1 || !ff.has_arst || GetSize(ff.sig_arst) != 1)
				continue;
			int d = ff_domain(cell);
			if (d < 0)
				continue;
			by_base[std::make_pair(d, arst_base(sigmap(ff.sig_arst[0])))].insert(cell);
		}
		for (auto &it : by_base) {
			pool<Cell *> &stages = it.second;
			if (stages.size() < 2)
				continue;
			// link each stage to the stage sampling its Q
			dict<Cell *, Cell *> nxt;
			pool<Cell *> heads;
			for (Cell *c : stages) {
				FfData cf(nullptr, c);
				SigBit q = sigmap(cf.sig_q[0]);
				RTLIL::State dc = d_const(cf.sig_d);
				if (dc != RTLIL::Sx && GetSize(cf.val_arst) == 1 &&
						cf.val_arst[0] == (dc == RTLIL::S1 ? RTLIL::S0 : RTLIL::S1))
					heads.insert(c);
				for (Cell *o : stages) {
					if (o == c)
						continue;
					FfData of(nullptr, o);
					if (sigmap(of.sig_d[0]) == q) {
						nxt[c] = o;
						break;
					}
				}
			}
			// walk head chains; a chain of >=2 stages is a synchronizer
			for (Cell *h : heads) {
				std::vector<Cell *> chain;
				pool<Cell *> seen;
				Cell *cur = h;
				FfData hf(nullptr, h);
				while (cur && seen.insert(cur).second) {
					FfData sf(nullptr, cur);
					if (GetSize(sf.val_arst) != 1 || sf.val_arst[0] != hf.val_arst[0])
						break;	// a stage resetting to the other value
					chain.push_back(cur);
					auto nit = nxt.find(cur);
					cur = nit != nxt.end() ? nit->second : nullptr;
				}
				if (GetSize(chain) < 2)
					continue;
				auto &slot = reset_chains[it.first];
				for (Cell *c : chain)
					slot.first.insert(c);
				FfData tf(nullptr, chain.back());
				slot.second.insert(sigmap(tf.sig_q[0]));
			}
		}
	}

	// classify one async-reset net on a domain-d FF:
	//   "reset-sync-stage"     the FF itself belongs to a >=2 chain
	//   "reset-sync-deassert"  its reset net is driven by a chain tail Q
	//   ""                     no synchronizer found (caller warns)
	std::string reset_class(int d_ff, Cell *cell, SigBit arst)
	{
		if (!reset_chains_built)
			build_reset_chains();
		SigBit base = arst_base(arst);
		auto it = reset_chains.find(std::make_pair(d_ff, base));
		if (it != reset_chains.end() && it->second.first.count(cell))
			return "reset-sync-stage";
		for (auto &rc : reset_chains)
			if (rc.first.first == d_ff && rc.second.second.count(base))
				return "reset-sync-deassert";
		return "";
	}

	// ---------------- reset synchronizer errors (cdc8) ----------------
	//
	// reset-glitch: an async reset net decoded combinationally from two or
	// more flop outputs launched by ONE clock.  Those bits can change on
	// the same edge, so the decode can glitch, and an async reset acts on
	// a glitch at once (assert needs no clock).  The cone is walked
	// through every combinational cell (bitwise cells per bit, others all
	// inputs) down to flop Qs, ports and constants.  A cone mixing at most
	// one flop bit per clock with ports (por_n & ~sw_rst_q) is not
	// flagged: a single input change through an AND/OR is hazard-free.
	// Reconvergence of one bit through logic is not detected.
	// Returns the launching domain(s) of the offending leaves, or empty.
	std::set<int> reset_glitch_domains(SigBit arst)
	{
		std::set<int> bad;
		dict<int, pool<SigBit>> leaves;
		pool<SigBit> seen;
		std::vector<SigBit> work = {sigmap(arst)};
		bool overflow = false;
		while (!work.empty()) {
			SigBit bit = work.back();
			work.pop_back();
			if (!bit.wire || !seen.insert(bit).second)
				continue;
			if (GetSize(seen) > 4096) {
				overflow = true;
				break;
			}
			auto dit = drivers.find(bit);
			if (dit == drivers.end())
				continue;	// port / undriven: not a flop leaf
			Cell *drv = dit->second.first;
			int yidx = dit->second.second;
			if (drv->is_builtin_ff()) {
				int d = ff_domain(drv);
				if (d >= 0)
					leaves[d].insert(bit);
				continue;
			}
			if (is_formal(drv) || !yosys_celltypes.cell_known(drv->type))
				continue;
			bool bitwise = drv->type.in(ID($not), ID($pos), ID($buf), ID($and), ID($or),
					ID($xor), ID($xnor), ID($mux), ID($bwmux));
			for (auto &conn : drv->connections()) {
				if (!drv->input(conn.first))
					continue;
				SigSpec in = sigmap(conn.second);
				if (bitwise && conn.first != ID::S) {
					if (yidx >= 0 && yidx < GetSize(in))
						work.push_back(in[yidx]);
				} else if (drv->type == ID($bwmux) && conn.first == ID::S) {
					if (yidx >= 0 && yidx < GetSize(in))
						work.push_back(in[yidx]);
				} else
					for (auto b : in)
						work.push_back(b);
			}
		}
		for (auto &it : leaves)
			if (GetSize(it.second) >= 2)
				bad.insert(it.first);
		if (overflow && bad.empty())
			bad.insert(-1);	// cone too large to judge: refuse the OK
		return bad;
	}

	// reset-unsync-foreign (cdc10): the launch domains of an async reset
	// bit, PER BIT.  bit_domains() is propagated per cell, so an own-domain
	// reset bit sliced from a wide cell whose other bits are foreign
	// carries the foreign domain too.  This walk follows the lane through
	// bitwise cells (as reset_glitch_domains does) down to flop Qs; where
	// it cannot follow exactly (unknown or formal cells, a lane outside a
	// narrower input, the size cap) it falls back to the cell-union
	// bit_domains() of that bit, so it never drops a real foreign leaf.
	// port is set when an input port is reached.
	std::set<int> arst_leaf_domains(SigBit arst, bool &port)
	{
		std::set<int> doms;
		pool<SigBit> seen;
		std::vector<SigBit> work = {sigmap(arst)};
		port = false;
		while (!work.empty()) {
			SigBit bit = work.back();
			work.pop_back();
			if (!bit.wire || !seen.insert(bit).second)
				continue;
			if (GetSize(seen) > 4096)
				return bit_domains(sigmap(arst));
			if (bit.wire->port_input)
				port = true;
			auto dit = drivers.find(bit);
			if (dit == drivers.end())
				continue;	// port / undriven
			Cell *drv = dit->second.first;
			int yidx = dit->second.second;
			if (drv->is_builtin_ff()) {
				for (int d : bit_domains(bit))
					doms.insert(d);
				continue;
			}
			if (is_formal(drv) || !yosys_celltypes.cell_known(drv->type)) {
				for (int d : bit_domains(bit))
					doms.insert(d);
				continue;
			}
			bool bitwise = drv->type.in(ID($not), ID($pos), ID($buf), ID($and), ID($or),
					ID($xor), ID($xnor), ID($mux), ID($bwmux));
			for (auto &conn : drv->connections()) {
				if (!drv->input(conn.first))
					continue;
				SigSpec in = sigmap(conn.second);
				bool lane = (bitwise && conn.first != ID::S) ||
						(drv->type == ID($bwmux) && conn.first == ID::S);
				if (lane && yidx >= 0 && yidx < GetSize(in))
					work.push_back(in[yidx]);
				else if (lane) {
					// narrower input (sign/zero extension): be conservative
					for (int d : bit_domains(bit))
						doms.insert(d);
					for (auto b : in)
						work.push_back(b);
				} else
					for (auto b : in)
						work.push_back(b);
			}
		}
		return doms;
	}

	// reset-sync-oneflop: the async reset net (through inverters) is the Q
	// of a flop H in the SAME domain whose D is a constant c and whose
	// async reset value is !c -- the head of a reset synchronizer -- and
	// H's own async reset comes from a foreign domain or an input port.
	// H's Q goes metastable when that reset deasserts near a clock edge,
	// and the consumers' reset tree then deasserts at an unknown time: one
	// stage is not a synchronizer.  A chain's later stages have D = Q, so
	// tapping a 2+ chain at its head is the same error.  On a match, srcs
	// is set to the raw reset's source description.
	bool reset_oneflop(int d_ff, Cell *cell, SigBit arst, std::string &srcs)
	{
		SigBit base = arst_base(arst);
		auto dit = drivers.find(base);
		if (dit == drivers.end())
			return false;
		Cell *h = dit->second.first;
		int hi = dit->second.second;
		if (h == cell || !h->is_builtin_ff() || ff_domain(h) != d_ff)
			return false;
		FfData hf(nullptr, h);
		if (!hf.has_clk || !hf.has_arst || GetSize(hf.sig_arst) != 1 || hi < 0 || hi >= hf.width)
			return false;
		SigSpec hd = sigmap(hf.sig_d);
		if (hd[hi].wire || (hd[hi].data != RTLIL::S0 && hd[hi].data != RTLIL::S1))
			return false;
		if (GetSize(hf.val_arst) <= hi || hf.val_arst[hi] != (hd[hi].data == RTLIL::S1 ? RTLIL::S0 : RTLIL::S1))
			return false;
		SigBit hr = sigmap(hf.sig_arst[0]);
		std::set<int> foreign;
		for (int d : bit_domains(hr))
			if (d != d_ff && family_of(d) != family_of(d_ff))
				foreign.insert(d);
		SigBit hb = arst_base(hr);
		bool external = foreign.empty() && hb.wire && hb.wire->port_input && domain_clks[d_ff] != hb;
		if (foreign.empty() && !external)
			return false;
		srcs = foreign.empty() ? "(external)" : join_domains(foreign);
		return true;
	}

	// ---------------- SDC pairing (read_sdc scratchpad data) ----------------
	//
	// When read_sdc has stored constraints on the design scratchpad, clock
	// targets map SDC clock names onto this module's domain names (domains
	// are named after their clock port), and set_clock_groups
	// -asynchronous / set_false_path clock pairs become an async-pair
	// set.  An unsynchronized crossing whose every (src clock, dst clock)
	// combination is declared asynchronous pairs with the declaration:
	// downgraded from ERROR to WARNING async-declared (the designer
	// waived it -- but a synchronizer is still recommended, so it stays
	// visible).  Synchronized crossings are unaffected.

	std::map<std::string, std::vector<std::string>> sdc_port_clocks;
	std::set<std::pair<std::string, std::string>> sdc_async_pairs;
	bool sdc_active = false;

	static bool sdc_glob(const std::string &pat, const std::string &s)
	{
		// * and ? only, iterative DP
		std::vector<char> prev(s.size() + 1), cur(s.size() + 1);
		prev[0] = 1;
		for (size_t i = 0; i <= pat.size(); i++) {
			char pc = i ? pat[i - 1] : 0;
			if (i) {
				cur.assign(s.size() + 1, 0);
				for (size_t j = 0; j <= s.size(); j++) {
					if (!prev[j])
						continue;
					if (pc == '*') {
						for (size_t k = j; k <= s.size(); k++)
							cur[k] = 1;
					} else if (j < s.size() && (pc == '?' || pc == s[j])) {
						cur[j + 1] = 1;
					}
				}
				prev.swap(cur);
			}
		}
		return prev[s.size()];
	}

	std::vector<std::string> sdc_match_domains(const SdcTarget &t)
	{
		std::vector<std::string> hits;
		if (t.kind != "port" && t.kind != "pin")
			return hits;
		for (auto &name : domain_names) {
			if (t.wildcard ? sdc_glob(t.pattern, name)
					: t.pattern == name)
				hits.push_back(name);
		}
		return hits;
	}

	void load_sdc(Design *design)
	{
		SdcConstraints c;
		if (!sdc_load_constraints(design, c))
			return;
		// clock name -> patterns from clock objects
		std::map<std::string, SdcClock *> by_name;
		for (auto &k : c.clocks)
			by_name[k.name] = &k;
		std::set<std::string> clock_names;
		for (auto &k : c.clocks)
			clock_names.insert(k.name);
		auto match_clock_names = [&](const std::vector<SdcTarget> &targets) {
			std::vector<std::string> out;
			for (auto &t : targets) {
				if (t.kind != "clock")
					continue;
				for (auto &cn : clock_names)
					if (t.wildcard ? sdc_glob(t.pattern, cn) : t.pattern == cn)
						out.push_back(cn);
			}
			return out;
		};
		for (auto &k : c.clocks)
			for (auto &t : k.targets)
				for (auto &dom : sdc_match_domains(t))
					sdc_port_clocks[dom].push_back(k.name);
		auto add_pairs = [&](const std::vector<std::string> &a,
				const std::vector<std::string> &b) {
			for (auto &x : a)
				for (auto &y : b) {
					sdc_async_pairs.insert(std::make_pair(x, y));
					sdc_async_pairs.insert(std::make_pair(y, x));
				}
		};
		for (auto &g : c.clock_groups) {
			if (!g.asynchronous)
				continue;
			std::vector<std::vector<std::string>> names;
			for (auto &grp : g.groups)
				names.push_back(match_clock_names(grp));
			for (size_t i = 0; i < names.size(); i++)
				for (size_t j = i + 1; j < names.size(); j++) {
					add_pairs(names[i], names[j]);
					add_pairs(names[j], names[i]);
				}
		}
		for (auto &p : c.path_exceptions) {
			if (p.kind != "false_path")
				continue;
			// a false path narrowed by -through waives only some paths
			// between the two clocks: it never waives the clock pair
			if (!p.through.empty()) {
				log("cdc: %s: set_false_path with -through not used for clock pairing\n", log_id(module->name));
				continue;
			}
			add_pairs(match_clock_names(p.from), match_clock_names(p.to));
		}
		sdc_active = !sdc_port_clocks.empty() || !sdc_async_pairs.empty();
		if (sdc_active)
			log("cdc: %s: SDC pairing active (%d clocks mapped, %d async pairs)\n",
					log_id(module->name), GetSize(sdc_port_clocks),
					GetSize(sdc_async_pairs));
	}

	// every (src clock, dst clock) combination declared async?
	bool async_declared(const std::set<int> &srcs, int dst)
	{
		if (!sdc_active)
			return false;
		auto dit = sdc_port_clocks.find(domain_names[dst]);
		if (dit == sdc_port_clocks.end() || dit->second.empty())
			return false;
		for (int s : srcs) {
			auto sit = sdc_port_clocks.find(domain_names[s]);
			if (sit == sdc_port_clocks.end() || sit->second.empty())
				return false;
			for (auto &sn : sit->second)
				for (auto &dn : dit->second)
					if (!sdc_async_pairs.count(std::make_pair(sn, dn)))
						return false;
		}
		return true;
	}

	// ---- synchronous reset in front of a flop D (cdc9, 2026-12-02) ----
	// proc turns `if (srst) q <= C; else q <= d;` into $mux(S=srst, C, d)
	// in front of q's D (either leg order, C constant).  When the select
	// carries no domain other than q's own (a q-domain logic cone or primary
	// inputs only), the mux only forces a known value: what q captures from
	// another domain is d, and a synchronizer stage with such a reset is
	// still a stage.  A select from any other domain, or two non-constant
	// legs (a real data mux), is not looked through.
	static constexpr int SRST_HOPS = 4;

	// one step: b is bit i of such a mux's Y; out = its non-constant leg
	bool srst_step(SigBit b, int d_ff, SigBit &out)
	{
		auto it = drivers.find(b);
		if (it == drivers.end() || it->second.first->type != ID($mux))
			return false;
		Cell *m = it->second.first;
		int i = it->second.second;
		SigSpec a = sigmap(m->getPort(ID::A)), bb = sigmap(m->getPort(ID::B)), s = sigmap(m->getPort(ID::S));
		if (GetSize(s) != 1 || i < 0 || i >= GetSize(a) || i >= GetSize(bb))
			return false;
		for (int d : bit_domains(s[0]))
			if (d != d_ff)
				return false;
		bool ca = a[i].wire == nullptr, cb = bb[i].wire == nullptr;
		if (ca == cb)
			return false;
		out = ca ? bb[i] : a[i];
		return true;
	}

	// the net a d_ff-domain flop with D bit b really captures
	SigBit srst_strip(SigBit b, int d_ff)
	{
		for (int hop = 0; hop < SRST_HOPS; hop++) {
			SigBit n;
			if (!srst_step(b, d_ff, n))
				break;
			b = n;
		}
		return b;
	}

	// Source side (a Gray register's own D): only what opt_dff could fold
	// into an $sdff is looked through.  A flop that also has an async (or
	// its own) reset keeps the mux as logic: there it is a functional flush,
	// and a one-sided flush of a Gray register is a multi-bit jump.
	SigBit src_strip(Cell *ffc, SigBit d)
	{
		FfData f(nullptr, ffc);
		if (f.has_arst || f.has_srst || f.has_sr || f.has_aload)
			return d;
		return srst_strip(d, ff_domain(ffc));
	}

	// one-hop view for reset-value checks: d = $mux of the srst_step form
	// with no second srst mux behind it; sel/sel_hi say when the constant
	// `val` is loaded.  Returns 0 (no srst mux), 1 (this view), -1 (nested).
	int srst_view(SigBit d, int d_ff, SigBit &data, SigBit &sel, bool &sel_hi, State &val)
	{
		SigBit n, n2;
		if (!srst_step(d, d_ff, n)) {
			data = d;
			return 0;
		}
		if (srst_step(n, d_ff, n2))
			return -1;
		Cell *m = drivers.at(d).first;
		int i = drivers.at(d).second;
		SigSpec a = sigmap(m->getPort(ID::A)), b = sigmap(m->getPort(ID::B));
		sel = sigmap(m->getPort(ID::S))[0];
		sel_hi = b[i].wire == nullptr;	// Y = S ? B : A
		val = sel_hi ? b[i].data : a[i].data;
		data = n;
		return 1;
	}

	// cells reading q, looking through such muxes that pass q on as their
	// selected data leg; `carried` = q plus those mux output bits.  A mux
	// that also reads q any other way (select, a real data leg) is a reader.
	void srst_readers(SigBit q, int d_ff, pool<Cell *> &readers, pool<SigBit> &carried)
	{
		std::vector<std::pair<SigBit, int>> todo;
		todo.push_back(std::make_pair(q, 0));
		carried.insert(q);
		while (!todo.empty()) {
			SigBit b = todo.back().first;
			int depth = todo.back().second;
			todo.pop_back();
			auto cit = consumers.find(b);
			if (cit == consumers.end())
				continue;
			for (Cell *c : cit->second) {
				if (c->type != ID($mux) || depth >= SRST_HOPS) {
					readers.insert(c);
					continue;
				}
				int uses = 0, through = 0;
				for (auto &conn : c->connections())
					if (c->input(conn.first))
						for (auto x : sigmap(conn.second))
							if (x == b)
								uses++;
				SigSpec y = sigmap(c->getPort(ID::Y));
				for (auto yb : y) {
					SigBit n;
					if (!srst_step(yb, d_ff, n) || n != b)
						continue;
					through++;
					if (!carried.count(yb)) {
						carried.insert(yb);
						todo.push_back(std::make_pair(yb, depth + 1));
					}
				}
				if (through < uses)
					readers.insert(c);
			}
		}
	}

	// Follow the synchronizer chain forward from the crossing FF: collect
	// consecutive flip-flops of domain d_ff, each Q bit feeding the next D
	// bit (possibly through a synchronous-reset mux, see srst_step).
	// Returns the chain (crossing FF first, synchronizer tail last);
	// 2+ entries mean the crossing is synchronized.
	std::vector<std::pair<Cell *, int>> sync_chain(Cell *cell, int qidx, int d_ff)
	{
		std::set<std::pair<Cell *, int>> visited;
		std::vector<std::pair<Cell *, int>> chain;
		visited.insert(std::make_pair(cell, qidx));
		chain.push_back(std::make_pair(cell, qidx));
		Cell *cur_cell = cell;
		int cur_idx = qidx;

		for (int hop = 0; hop < 8; hop++) {
			FfData cur_ff(nullptr, cur_cell);
			if (cur_idx < 0 || cur_idx >= GetSize(cur_ff.sig_q))
				break;
			SigBit cur = sigmap(cur_ff.sig_q[cur_idx]);

			pool<Cell *> readers;
			pool<SigBit> carried;
			srst_readers(cur, d_ff, readers, carried);

			std::vector<std::pair<Cell *, int>> cands;
			for (Cell *c : readers) {
				if (!c->is_builtin_ff())
					continue;
				if (ff_domain(c) != d_ff)
					continue;
				FfData g(nullptr, c);
				SigSpec gd = sigmap(g.sig_d);
				for (int j = 0; j < GetSize(gd); j++) {
					if (srst_strip(gd[j], d_ff) != cur)
						continue;
					if (visited.count(std::make_pair(c, j)))
						continue;
					bool pure = true;
					for (int d : bit_domains(srst_strip(gd[j], d_ff)))
						if (d != d_ff) {
							pure = false;
							break;
						}
					if (!pure)
						continue;
					cands.push_back(std::make_pair(c, j));
				}
			}
			if (cands.empty())
				break;
			std::sort(cands.begin(), cands.end(), [](const std::pair<Cell *, int> &a, const std::pair<Cell *, int> &b) {
				if (a.first->name != b.first->name)
					return a.first->name < b.first->name;
				return a.second < b.second;
			});

			visited.insert(cands.front());
			chain.push_back(cands.front());
			cur_cell = cands.front().first;
			cur_idx = cands.front().second;
		}
		return chain;
	}

	bool is_synchronized(Cell *cell, int qidx, int d_ff)
	{
		return GetSize(sync_chain(cell, qidx, d_ff)) >= 2;
	}

	// Forward cone of a sync FF's Q bit: every comb cell traversed (into
	// `comb`) and every FF reached as a sink (any clock domain -- a sink
	// ends the walk), at (cell, bit index) granularity: a 4-bit vector
	// synchronizer's bits all terminate at the same next-stage FF cell,
	// and cell-level sink sharing would falsely call them reconvergent.
	// Two synced crossings of one group whose cones share a comb cell or
	// a sink (cell,idx) pair reconverge in the destination domain; a
	// crossing whose cone shares nothing with its group siblings is an
	// independent synchronizer even when the group carries a bus.
	void q_cone(Cell *ff, int qidx, pool<Cell *> &comb, pool<std::pair<Cell *, int>> &sinks)
	{
		FfData ffdata(nullptr, ff);
		if (qidx < 0 || qidx >= GetSize(ffdata.sig_q))
			return;
		pool<SigBit> seen;
		std::vector<SigBit> work;
		SigBit start = sigmap(ffdata.sig_q[qidx]);
		seen.insert(start);
		work.push_back(start);
		while (!work.empty()) {
			SigBit bit = work.back();
			work.pop_back();
			auto cit = consumers.find(bit);
			if (cit == consumers.end())
				continue;
			for (Cell *c : cit->second) {
				if (c->is_builtin_ff()) {
					int didx = -1;
					FfData cf(nullptr, c);
					SigSpec d = sigmap(cf.sig_d);
					for (int j = 0; j < GetSize(d); j++)
						if (d[j] == bit) {
							didx = j;
							break;
						}
					sinks.insert(std::make_pair(c, didx));
					continue;
				}
				if (!comb.insert(c).second)
					continue;
				for (auto &conn : c->connections())
					if (c->output(conn.first))
						for (auto obit : sigmap(conn.second))
							if (obit.wire && seen.insert(obit).second)
								work.push_back(obit);
			}
		}
	}

	// Source side of a Gray-coded bus: every seed bit must be produced by a
	// $xor encoder of the shape gray[i] = w[i] ^ w[i+1] over one common
	// source vector w (matching bin -> bin ^ (bin >> 1)), with the bits
	// spanning a contiguous, monotonic run of w and only the last bit's
	// neighbor constant (gray[MSB] = w[MSB] ^ 0).  The encoder is located
	// on the seed bit itself; a registered encoder output is hopped across
	// before checking.  Seeds are the crossing D bits (ordered by (ffcell,
	// qidx)) for the crossing case and the $eq operand bits for the
	// EQ-compare case.  When `dom` >= 0, every flip-flop hopped through on
	// the way back to the encoder $xor must belong to clock domain `dom`,
	// so a foreign/source-domain vector is never accepted as local Gray.
	bool gray_encoder(const std::vector<SigBit> &dbits, int dom, std::vector<SigBit> *wbits_out = nullptr)
	{
		int n = GetSize(dbits);
		std::vector<std::vector<std::pair<SigBit, SigBit>>> opts(n);
		for (int k = 0; k < n; k++) {
			SigBit dbit = dbits[k];
			Cell *x = nullptr;
			for (int hop = 0; hop < 4; hop++) {
				auto dit = drivers.find(dbit);
				if (dit == drivers.end())
					return false;
				x = dit->second.first;
				if (!x->is_builtin_ff())
					break;
				if (dom >= 0 && ff_domain(x) != dom)
					return false;
				FfData ff(nullptr, x);
				SigSpec q = sigmap(ff.sig_q), d = sigmap(ff.sig_d);
				int idx = -1;
				for (int i = 0; i < GetSize(q); i++)
					if (q[i] == dbit) {
						idx = i;
						break;
					}
				if (idx < 0 || idx >= GetSize(d))
					return false;
				// a register's own synchronous reset is not part of the
				// encoder (as for an $sdff or an async reset)
				dbit = src_strip(x, sigmap(d[idx]));
			}
			if (x == nullptr || x->type != ID($xor))
				return false;
			SigSpec y = sigmap(x->getPort(ID::Y));
			SigSpec a = sigmap(x->getPort(ID::A));
			SigSpec b = sigmap(x->getPort(ID::B));
			int yidx = -1;
			for (int i = 0; i < GetSize(y); i++)
				if (y[i] == dbit) {
					yidx = i;
					break;
				}
			if (yidx < 0 || yidx >= GetSize(a) || yidx >= GetSize(b))
				return false;
			SigBit in[2] = {a[yidx], b[yidx]};
			for (int swap = 0; swap < 2; swap++) {
				SigBit cur = in[swap], nxt = in[swap ^ 1];
				if (cur.wire == nullptr)
					continue;
				if (nxt.wire != nullptr) {
					if (nxt.wire != cur.wire)
						continue;
					int dn = nxt.offset - cur.offset;
					if (dn != 1 && dn != -1)
						continue;
				} else if (k != n - 1) {
					continue;
				}
				opts[k].push_back(std::make_pair(cur, nxt));
			}
			if (opts[k].empty())
				return false;
		}
		// Pick one orientation per bit so adjacent bits share the w
		// neighbor: gray[i+1]'s w bit must be gray[i]'s nxt bit, with the
		// offsets stepping one way through a single wire.
		long nodes = 0;
		std::vector<SigBit> chosen(n);
		std::function<bool(int, Wire *, int, int, SigBit)> dfs = [&](int k, Wire *w, int prev_off, int step, SigBit prev_nxt) {
			if (++nodes > 100000) {
				bound_hits++;
				return false;
			}
			if (k == n)
				return true;
			for (auto &opt : opts[k]) {
				SigBit cur = opt.first, nxt = opt.second;
				if (w != nullptr && cur.wire != w)
					continue;
				if (k > 0) {
					if (cur != prev_nxt)
						continue;
					int d = cur.offset - prev_off;
					if (d != 1 && d != -1)
						continue;
					if (step != 0 && d != step)
						continue;
					if (step == 0)
						step = d;
				}
				chosen[k] = cur;
				if (dfs(k + 1, w != nullptr ? w : cur.wire, cur.offset, step, nxt))
					return true;
			}
			return false;
		};
		if (!dfs(0, nullptr, 0, 0, SigBit()))
			return false;
		if (wbits_out)
			*wbits_out = chosen;
		return true;
	}

	// Gray step check: a Gray-coded value changes at most one bit per
	// source clock only if the binary vector it encodes steps by +1, -1 or
	// holds.  The vector must be register Q bits; SAT proves D - Q in
	// {0, +1, -1} (mod 2^n) over the D cone for EVERY current state and
	// input (a sufficient check: a counter that loads arbitrary values, or
	// steps by 3, fails it).  Unsupported cells or a non-register vector:
	// unverified.
	// Cummings form (fifo, 2026-11-30): the encoded vector is the NEXT
	// binary value bnext (comb), and both the Gray register G (D =
	// bin2gray(bnext)) and a binary register B (D = bnext) load it on the
	// same clock, enable and reset; with G's reset value equal to
	// bin2gray(B's) the invariant G = bin2gray(B) holds after the first edge
	// or reset, so G steps by one bit iff bnext - B.Q is in {0, +1, -1}.
	bool gray_next_step_ok(const std::vector<SigBit> &wbits, const std::vector<SigBit> &gbits)
	{
		int n = GetSize(wbits);
		std::vector<std::pair<Cell *, int>> gff, bff;
		for (auto g : gbits) {
			auto dit = drivers.find(sigmap(g));
			if (dit == drivers.end() || !dit->second.first->is_builtin_ff())
				return false;
			gff.push_back(dit->second);
		}
		FfData ref(nullptr, gff.front().first);
		if (!ref.has_clk || ref.has_aload || ref.has_sr || GetSize(ref.sig_clk) != 1)
			return false;
		auto same_ctl = [&](Cell *cell) {
			FfData f(nullptr, cell);
			if (!f.has_clk || f.has_aload || f.has_sr || GetSize(f.sig_clk) != 1)
				return false;
			if (sigmap(f.sig_clk) != sigmap(ref.sig_clk) || f.pol_clk != ref.pol_clk)
				return false;
			if (f.has_ce != ref.has_ce || (f.has_ce && (sigmap(f.sig_ce) != sigmap(ref.sig_ce) || f.pol_ce != ref.pol_ce)))
				return false;
			if (f.has_arst != ref.has_arst || (f.has_arst && (sigmap(f.sig_arst) != sigmap(ref.sig_arst) || f.pol_arst != ref.pol_arst)))
				return false;
			if (f.has_srst != ref.has_srst || (f.has_srst && (sigmap(f.sig_srst) != sigmap(ref.sig_srst) ||
					f.pol_srst != ref.pol_srst || f.ce_over_srst != ref.ce_over_srst)))
				return false;
			return true;
		};
		// a synchronous reset left as a $mux in front of D (proc without
		// opt_dff) counts as the register's srst: one hop, one common
		// select and polarity over every G and B bit, or none at all
		int msrst = -2;
		SigBit msel;
		bool msel_hi = false;
		auto mux_ctl = [&](Cell *cell, SigBit d, SigBit &data, State &val) {
			FfData f(nullptr, cell);
			SigBit sel;
			bool hi = false;
			int v = srst_view(d, ff_domain(cell), data, sel, hi, val);
			if (v < 0 || (v == 1 && (f.has_arst || f.has_srst)))
				return false;
			if (msrst == -2) {
				msrst = v;
				msel = sel;
				msel_hi = hi;
				return true;
			}
			return v == msrst && (v == 0 || (sel == msel && hi == msel_hi));
		};
		// each G bit's D is a $xor output (one register stage, no pipeline)
		SigSpec gd, grst;
		for (auto &p : gff) {
			if (!same_ctl(p.first))
				return false;
			FfData f(nullptr, p.first);
			SigBit d;
			State mval = State::Sx;
			if (!mux_ctl(p.first, sigmap(f.sig_d[p.second]), d, mval))
				return false;
			if (msrst == 1)
				grst.append(mval);
			auto dit = drivers.find(d);
			if (dit == drivers.end() || dit->second.first->type != ID($xor))
				return false;
			gd.append(d);
			if (f.has_arst)
				grst.append(f.val_arst[p.second]);
			else if (f.has_srst)
				grst.append(f.val_srst[p.second]);
		}
		// B: a register of the same control that loads each bnext bit
		SigSpec bq, brst;
		for (auto w : wbits) {
			Cell *found = nullptr;
			int idx = -1;
			SigBit ws = sigmap(w);
			for (auto cell : module->cells()) {
				if (!cell->is_builtin_ff())
					continue;
				FfData f(nullptr, cell);
				SigSpec d = sigmap(f.sig_d);
				for (int k = 0; k < GetSize(d); k++)
					if (srst_strip(d[k], ff_domain(cell)) == ws && same_ctl(cell)) {
						found = cell;
						idx = k;
						break;
					}
				if (found)
					break;
			}
			if (!found)
				return false;
			FfData f(nullptr, found);
			SigBit bdata;
			State mval = State::Sx;
			if (!mux_ctl(found, sigmap(f.sig_d[idx]), bdata, mval) || bdata != ws)
				return false;
			if (msrst == 1)
				brst.append(mval);
			bq.append(sigmap(f.sig_q[idx]));
			bff.push_back(std::make_pair(found, idx));
			if (f.has_arst)
				brst.append(f.val_arst[idx]);
			else if (f.has_srst)
				brst.append(f.val_srst[idx]);
		}
		// comb cone of `outs` back to (not through) flops and `stop` bits
		auto cone_of = [&](const SigSpec &outs, const pool<SigBit> &stop, pool<Cell *> &cone) {
			std::vector<SigBit> work;
			pool<SigBit> seen;
			for (auto b : outs)
				if (b.wire && !stop.count(b) && seen.insert(b).second)
					work.push_back(b);
			while (!work.empty()) {
				SigBit b = work.back();
				work.pop_back();
				auto dit = drivers.find(b);
				if (dit == drivers.end())
					continue;
				Cell *drv = dit->second.first;
				if (drv->is_builtin_ff() || drv->type.in(ID($dl), ID($dlatch)))
					continue;
				if (!cone.insert(drv).second)
					continue;
				if (GetSize(cone) > 2000) {
					bound_hits++;
					return false;
				}
				for (auto &conn : drv->connections())
					if (drv->input(conn.first))
						for (auto ib : sigmap(conn.second))
							if (ib.wire && !stop.count(ib) && seen.insert(ib).second)
								work.push_back(ib);
			}
			return true;
		};
		SigSpec ws;
		for (auto w : wbits)
			ws.append(sigmap(w));
		// reset consistency: G's reset value = encoder(B's reset value)
		if (ref.has_arst || ref.has_srst || msrst == 1) {
			if (GetSize(grst) != GetSize(gd) || GetSize(brst) != n || !grst.is_fully_const() || !brst.is_fully_const())
				return false;
			pool<SigBit> stop;
			for (auto b : ws)
				stop.insert(b);
			pool<Cell *> enc;
			if (!cone_of(gd, stop, enc))
				return false;
			ezSatPtr ez;
			SatGen satgen(ez.get(), &sigmap);
			for (Cell *c : enc)
				if (!satgen.importCell(c))
					return false;
			std::vector<int> wv = satgen.importSigSpec(ws), gv = satgen.importSigSpec(gd);
			std::vector<int> wr = satgen.importSigSpec(brst), gr = satgen.importSigSpec(grst);
			if (ez->solve(ez->vec_eq(wv, wr), ez->NOT(ez->vec_eq(gv, gr))))
				return false;
		}
		// step: bnext - B.Q in {0, +1, -1} for every state and input
		pool<Cell *> cone;
		if (!cone_of(ws, pool<SigBit>(), cone))
			return false;
		ezSatPtr ez;
		SatGen satgen(ez.get(), &sigmap);
		for (Cell *c : cone)
			if (!satgen.importCell(c))
				return false;
		std::vector<int> qv = satgen.importSigSpec(bq), dv = satgen.importSigSpec(ws);
		std::vector<int> one = ez->vec_const_unsigned(1, n);
		int same = ez->vec_eq(dv, qv);
		int up = ez->vec_eq(dv, ez->vec_add(qv, one));
		int down = ez->vec_eq(dv, ez->vec_sub(qv, one));
		return !ez->solve(ez->NOT(ez->OR(same, ez->OR(up, down))));
	}

	// Gray register form (cdc7, 2026-12-01): the crossing bits are the Q
	// of one source register G (D cone may read G itself, e.g. a
	// Gray-only pointer g <= b2g(g2b(g) + inc)); SAT proves D ^ Q has at
	// most one bit set for EVERY current state and input.  Every G state
	// is checked, so no invariant is needed; a Cummings pair (G loads the
	// encoding of a separate binary register's next value) fails this
	// check and is handled by gray_next_step_ok.
	bool gray_reg_step_ok(const std::vector<SigBit> &gbits)
	{
		SigSpec q, dsig;
		int dom = -1;
		for (auto g : gbits) {
			SigBit b = sigmap(g);
			auto dit = drivers.find(b);
			if (dit == drivers.end() || !dit->second.first->is_builtin_ff())
				return false;
			Cell *cell = dit->second.first;
			if (cell->type.in(ID($dl), ID($dlatch)))
				return false;
			FfData ff(nullptr, cell);
			int idx = dit->second.second;
			if (!ff.has_clk || ff.has_aload || ff.has_sr || idx < 0 || idx >= GetSize(ff.sig_d))
				return false;
			int d = ff_domain(cell);
			if (d < 0 || (dom >= 0 && d != dom))
				return false;
			dom = d;
			q.append(b);
			// the register's own synchronous reset is not a step (as for $sdff)
			dsig.append(src_strip(cell, sigmap(ff.sig_d[idx])));
		}
		int n = GetSize(q);
		if (n < 2)
			return false;
		pool<Cell *> cone;
		std::vector<SigBit> work;
		pool<SigBit> seen;
		for (auto b : dsig)
			if (b.wire && seen.insert(b).second)
				work.push_back(b);
		while (!work.empty()) {
			SigBit b = work.back();
			work.pop_back();
			auto dit = drivers.find(b);
			if (dit == drivers.end())
				continue;
			Cell *drv = dit->second.first;
			if (drv->is_builtin_ff() || drv->type.in(ID($dl), ID($dlatch)))
				continue;
			if (!cone.insert(drv).second)
				continue;
			if (GetSize(cone) > 2000) {
				bound_hits++;
				return false;
			}
			for (auto &conn : drv->connections())
				if (drv->input(conn.first))
					for (auto ib : sigmap(conn.second))
						if (ib.wire && seen.insert(ib).second)
							work.push_back(ib);
		}
		ezSatPtr ez;
		SatGen satgen(ez.get(), &sigmap);
		for (Cell *c : cone)
			if (!satgen.importCell(c))
				return false;
		std::vector<int> qv = satgen.importSigSpec(q), dv = satgen.importSigSpec(dsig);
		std::vector<int> x = ez->vec_xor(dv, qv);
		std::vector<int> xm1 = ez->vec_sub(x, ez->vec_const_unsigned(1, n));
		// x & (x - 1) == 0  <=>  at most one bit of x is set
		int le1 = ez->vec_eq(ez->vec_and(x, xm1), ez->vec_const_unsigned(0, n));
		return !ez->solve(ez->NOT(le1));
	}

	bool gray_step_ok(std::vector<SigBit> wbits, const std::vector<SigBit> *gbits = nullptr)
	{
		if (gbits != nullptr && gray_reg_step_ok(*gbits))
			return true;
		int n = GetSize(wbits);
		if (n < 1)
			return false;
		std::sort(wbits.begin(), wbits.end(), [](const SigBit &a, const SigBit &b) {
			if (a.wire != b.wire)
				return a.wire->name < b.wire->name;
			return a.offset < b.offset;
		});
		for (int i = 1; i < n; i++)
			if (wbits[i].wire != wbits[0].wire || wbits[i].offset != wbits[i - 1].offset + 1)
				return false;
		for (auto b : wbits) {
			auto dit = drivers.find(sigmap(b));
			if (dit == drivers.end() || !dit->second.first->is_builtin_ff())
				return gbits != nullptr && gray_next_step_ok(wbits, *gbits);
		}
		SigSpec q, dsig;
		for (auto b : wbits) {
			auto dit = drivers.find(sigmap(b));
			if (dit == drivers.end() || !dit->second.first->is_builtin_ff())
				return false;
			FfData ff(nullptr, dit->second.first);
			int idx = dit->second.second;
			if (!ff.has_clk || idx < 0 || idx >= GetSize(ff.sig_d))
				return false;
			q.append(sigmap(b));
			dsig.append(sigmap(ff.sig_d[idx]));
		}
		// backward comb cone of the D bits, stopping at FF Q / ports
		pool<Cell *> cone;
		std::vector<SigBit> work;
		pool<SigBit> seen;
		for (auto b : dsig)
			if (b.wire && seen.insert(b).second)
				work.push_back(b);
		while (!work.empty()) {
			SigBit b = work.back();
			work.pop_back();
			auto dit = drivers.find(b);
			if (dit == drivers.end())
				continue;
			Cell *drv = dit->second.first;
			if (drv->is_builtin_ff() || drv->type.in(ID($dl), ID($dlatch)))
				continue;
			if (!cone.insert(drv).second)
				continue;
			if (GetSize(cone) > 2000) {
				bound_hits++;
				return false;
			}
			for (auto &conn : drv->connections()) {
				if (!drv->input(conn.first))
					continue;
				for (auto ib : sigmap(conn.second))
					if (ib.wire && seen.insert(ib).second)
						work.push_back(ib);
			}
		}
		ezSatPtr ez;
		SatGen satgen(ez.get(), &sigmap);
		for (Cell *c : cone)
			if (!satgen.importCell(c))
				return false;
		std::vector<int> qv = satgen.importSigSpec(q), dv = satgen.importSigSpec(dsig);
		std::vector<int> one = ez->vec_const_unsigned(1, n);
		int same = ez->vec_eq(dv, qv);
		int up = ez->vec_eq(dv, ez->vec_add(qv, one));
		int down = ez->vec_eq(dv, ez->vec_sub(qv, one));
		return !ez->solve(ez->NOT(ez->OR(same, ez->OR(up, down))));
	}

	bool gray_encoder(const std::vector<Crossing> &comp)
	{
		std::vector<SigBit> dbits;
		for (auto &c : comp)
			dbits.push_back(c.dbit);
		return gray_encoder(dbits, -1);
	}

	// Destination side of a Gray-coded bus: the synchronizer tail Q bits
	// must feed a prefix-XOR decoder chain -- n synced bits reconverge in
	// exactly n-1 shared $xor cells, the chain head taking two fresh
	// synced Q bits and every further cell the running prefix (the previous
	// cell's Y) plus one fresh synced Q bit, consuming all n synced Q bits
	// exactly once.  A parity tree also has n-1 cells but its inner nodes
	// take two prefixes, and an $eq compare is not $xor at all, so neither
	// upgrades.  The chain is searched in the union of the bits' forward
	// cones (a prefix chain's head is unreachable from the low bits, so a
	// plain cone intersection can never contain it).
	bool gray_decoder(const std::vector<Crossing> &comp)
	{
		int n = GetSize(comp);
		// every chain stage from the second on is a synchronized copy of
		// bit k: a pass-through register after the second stage (e.g. one
		// bit of a registered decode, val[3] <= s2[3]) extends the chain
		// for that bit alone, so the logic may read any of them (cdc7);
		// every bit one decoder or compare consumes must come from the SAME
		// stage (qstage): stages are samples of different clk cycles, and a
		// mix can decode to a value outside old..new
		dict<SigBit, int> qidx, qstage;
		pool<Cell *> xorpool;
		for (int k = 0; k < n; k++) {
			auto chain = sync_chain(comp[k].ffcell, comp[k].qidx, comp[k].dst);
			if (GetSize(chain) < 2)
				return false;
			for (int s = 1; s < GetSize(chain); s++) {
				Cell *st = chain[s].first;
				FfData ff(nullptr, st);
				if (chain[s].second < 0 || chain[s].second >= GetSize(ff.sig_q))
					return false;
				SigBit qb = sigmap(ff.sig_q[chain[s].second]);
				if (qidx.count(qb) && qidx.at(qb) != k)
					return false;
				qidx[qb] = k;
				qstage[qb] = s;
				pool<Cell *> comb;
				pool<std::pair<Cell *, int>> sinks;
				q_cone(st, chain[s].second, comb, sinks);
				for (Cell *c : comb)
					if (c->type == ID($xor))
						xorpool.insert(c);
			}
		}
		if (xorpool.empty())
			return false;
		struct Cand {
			SigBit y, p, q;
		};
		std::vector<Cand> cands;
		for (Cell *c : xorpool) {
			SigSpec y = sigmap(c->getPort(ID::Y));
			SigSpec a = sigmap(c->getPort(ID::A));
			SigSpec b = sigmap(c->getPort(ID::B));
			for (int i = 0; i < GetSize(y) && i < GetSize(a) && i < GetSize(b); i++) {
				if (a[i] == b[i])
					continue;
				cands.push_back({y[i], a[i], b[i]});
			}
		}
		long nodes = 0;
		int stage = -1;
		std::function<bool(SigBit, std::vector<char> &, int)> dfs = [&](SigBit prefy, std::vector<char> &used, int depth) {
			if (++nodes > 100000) {
				bound_hits++;
				return false;
			}
			if (depth == n - 1)
				return true;
			for (auto &cd : cands) {
				int qi = -1;
				if (cd.p == prefy && qidx.count(cd.q) && qstage[cd.q] == stage)
					qi = qidx[cd.q];
				else if (cd.q == prefy && qidx.count(cd.p) && qstage[cd.p] == stage)
					qi = qidx[cd.p];
				else
					continue;
				if (used[qi])
					continue;
				used[qi] = 1;
				if (dfs(cd.y, used, depth + 1))
					return true;
				used[qi] = 0;
			}
			return false;
		};
		for (auto &cd : cands) {
			if (!qidx.count(cd.p) || !qidx.count(cd.q) || qidx[cd.p] == qidx[cd.q] || qstage[cd.p] != qstage[cd.q])
				continue;
			stage = qstage[cd.p];
			std::vector<char> used(n, 0);
			used[qidx[cd.p]] = 1;
			used[qidx[cd.q]] = 1;
			if (dfs(cd.y, used, 1))
				return true;
		}
		return false;
	}

	// EQ-compare Gray recognition (async FIFO full/empty style): the synced
	// tail Q bits of the component reconverge at a $eq cell against a local
	// Gray-coded vector.  One operand, bit by bit, must resolve through a
	// bounded chain of single-bit inverters ($not, or $xor with a constant
	// 1 -- so per-bit polarity such as FIFO full-flag inversion is allowed)
	// to exactly the set of synced tail Q bits, each used once; the other
	// operand must pass the Gray-encoder shape test with every hopped
	// flip-flop in the component's destination domain.  A binary (non-Gray)
	// local vector fails the shape test, and a foreign/source-domain vector
	// fails the domain check, so neither upgrades.
	bool eq_gray_compare(const std::vector<Crossing> &comp)
	{
		int n = GetSize(comp);
		// every chain stage from the second on is a synchronized copy of
		// bit k: a pass-through register after the second stage (e.g. one
		// bit of a registered decode, val[3] <= s2[3]) extends the chain
		// for that bit alone, so the logic may read any of them (cdc7);
		// every bit one decoder or compare consumes must come from the SAME
		// stage (qstage): stages are samples of different clk cycles, and a
		// mix can decode to a value outside old..new
		dict<SigBit, int> qidx, qstage;
		pool<Cell *> eqpool;
		for (int k = 0; k < n; k++) {
			auto chain = sync_chain(comp[k].ffcell, comp[k].qidx, comp[k].dst);
			if (GetSize(chain) < 2)
				return false;
			for (int s = 1; s < GetSize(chain); s++) {
				Cell *st = chain[s].first;
				FfData ff(nullptr, st);
				if (chain[s].second < 0 || chain[s].second >= GetSize(ff.sig_q))
					return false;
				SigBit qb = sigmap(ff.sig_q[chain[s].second]);
				if (qidx.count(qb) && qidx.at(qb) != k)
					return false;
				qidx[qb] = k;
				qstage[qb] = s;
				pool<Cell *> comb;
				pool<std::pair<Cell *, int>> sinks;
				q_cone(st, chain[s].second, comb, sinks);
				for (Cell *c : comb)
					if (c->type == ID($eq))
						eqpool.insert(c);
			}
		}
		if (eqpool.empty())
			return false;

		// Resolve one synced-side operand bit back through up to 4 hops of
		// single-bit inverters to a synced tail Q bit; returns its component
		// index or -1.  A direct (uninverted) tail Q bit resolves in 0 hops.
		int last_stage = -1;
		auto resolve_q = [&](SigBit bit) -> int {
			for (int hop = 0; hop < 4; hop++) {
				auto qit = qidx.find(bit);
				if (qit != qidx.end()) {
					last_stage = qstage[bit];
					return qit->second;
				}
				auto dit = drivers.find(bit);
				if (dit == drivers.end())
					return -1;
				Cell *x = dit->second.first;
				int yidx = dit->second.second;
				SigBit nxt;
				if (x->type == ID($not)) {
					SigSpec a = sigmap(x->getPort(ID::A));
					if (yidx < 0 || yidx >= GetSize(a))
						return -1;
					nxt = a[yidx];
				} else if (x->type == ID($xor)) {
					SigSpec a = sigmap(x->getPort(ID::A));
					SigSpec b = sigmap(x->getPort(ID::B));
					if (yidx < 0 || yidx >= GetSize(a) || yidx >= GetSize(b))
						return -1;
					if (a[yidx].wire == nullptr && a[yidx].data == RTLIL::S1)
						nxt = b[yidx];
					else if (b[yidx].wire == nullptr && b[yidx].data == RTLIL::S1)
						nxt = a[yidx];
					else
						return -1;
				} else
					return -1;
				bit = sigmap(nxt);
			}
			if (!qidx.count(bit))
				return -1;
			last_stage = qstage[bit];
			return qidx[bit];
		};

		for (Cell *eq : eqpool) {
			SigSpec a = sigmap(eq->getPort(ID::A));
			SigSpec b = sigmap(eq->getPort(ID::B));
			if (GetSize(a) != n || GetSize(b) != n)
				continue;
			for (int side = 0; side < 2; side++) {
				SigSpec synced = side ? b : a;
				SigSpec local = side ? a : b;
				std::vector<char> used(n, 0);
				bool sok = true;
				int stage0 = -1;
				for (int i = 0; i < n; i++) {
					int qi = resolve_q(sigmap(synced[i]));
					if (qi >= 0 && i == 0)
						stage0 = last_stage;
					if (qi < 0 || used[qi] || last_stage != stage0) {
						sok = false;
						break;
					}
					used[qi] = 1;
				}
				if (!sok)
					continue;
				std::vector<SigBit> lbits;
				for (int i = 0; i < n; i++)
					lbits.push_back(sigmap(local[i]));
				if (gray_encoder(lbits, comp[0].dst))
					return true;
			}
		}
		return false;
	}

	void find_crossings()
	{
		std::vector<Crossing> crossings;

		for (auto cell : module->cells()) {
			if (!cell->is_builtin_ff())
				continue;
			FfData ff(nullptr, cell);
			if (!ff.has_clk)
				continue;
			int d_ff = ff_domain(cell);
			if (d_ff < 0)
				continue;
			std::string cname = cell->name.unescape();

			if (GetSize(ff.sig_d) == ff.width) {
				SigSpec dsig = sigmap(ff.sig_d);
				for (int i = 0; i < ff.width; i++) {
					// a destination-side synchronous reset in front of D
					// only forces a constant: the crossing net is behind it
					// (and its domains are exact, a wide mux's are per cell)
					SigBit xbit = srst_strip(dsig[i], d_ff);
					std::set<int> foreign, kin;
					for (int d : bit_domains(xbit))
						if (d != d_ff) {
							if (family_of(d) == family_of(d_ff))
								kin.insert(d);
							else
								foreign.insert(d);
						}
					if (!kin.empty())
						findings.push_back({"OK", "same-clock-family", join_domains(kin),
								domain_names[d_ff], bit_name(xbit), cname});
					if (foreign.empty())
						continue;
					Crossing c{d_ff, foreign, bit_name(xbit), xbit, cname,
							is_synchronized(cell, i, d_ff), cell, i};
					if (c.synced) {
						// the first stage is metastable: only the second
						// stage may read it (assertions that observe it are
						// not hardware and do not count), also when it reaches
						// the second stage through a synchronous-reset mux
						auto chain = sync_chain(cell, i, d_ff);
						SigBit q1 = sigmap(ff.sig_q[i]);
						pool<Cell *> readers;
						pool<SigBit> carried;
						srst_readers(q1, d_ff, readers, carried);
						for (auto b : carried)
							if (out_port_bits.count(b))
								c.fanout = true;
						for (Cell *u : readers)
							if (u != chain[1].first && !is_formal(u))
								c.fanout = true;
						// the crossing net must be a launch flop's Q: logic
						// between the source flops and the synchronizer can
						// glitch, and a glitch is what the synchronizer then
						// captures
						auto dit = drivers.find(xbit);
						if (dit != drivers.end() && !dit->second.first->is_builtin_ff())
							c.comb = true;
					}
					crossings.push_back(c);
				}
			}

			auto check_control = [&](SigSpec sig, const char *tag) {
				if (GetSize(sig) != 1)
					return;
				SigBit bit = sigmap(sig[0]);
				std::set<int> foreign, kin;
				for (int d : bit_domains(bit))
					if (d != d_ff) {
						if (family_of(d) == family_of(d_ff))
							kin.insert(d);
						else
							foreign.insert(d);
					}
				if (!kin.empty())
					findings.push_back({"OK", "same-clock-family", join_domains(kin),
							domain_names[d_ff], bit_name(bit) + tag, cname});
				if (foreign.empty())
					return;
				crossings.push_back({d_ff, foreign, bit_name(bit) + tag, bit, cname, false});
			};
			if (ff.has_ce)
				check_control(ff.sig_ce, " (ce)");
			if (ff.has_srst)
				check_control(ff.sig_srst, " (srst)");

			if (ff.has_arst && GetSize(ff.sig_arst) == 1) {
				SigBit bit = sigmap(ff.sig_arst[0]);
				std::set<int> foreign;
				for (int d : bit_domains(bit))
					if (d != d_ff && family_of(d) != family_of(d_ff))
						foreign.insert(d);
				bool external = foreign.empty() && bit.wire && bit.wire->port_input &&
						domain_clks[d_ff] != bit;
				std::string cls = reset_class(d_ff, cell, bit);
				std::set<int> glitch = reset_glitch_domains(bit);
				std::string osrcs;
				if (!glitch.empty()) {
					// checked first: a glitch-decoded reset is never OK,
					// even when it feeds a well-formed synchronizer
					findings.push_back({"ERROR", "reset-glitch",
							glitch.count(-1) ? std::string("(cone too large)") : join_domains(glitch),
							domain_names[d_ff], bit_name(bit), cname});
				} else if (reset_oneflop(d_ff, cell, bit, osrcs)) {
					findings.push_back({"ERROR", "reset-sync-oneflop", osrcs,
							domain_names[d_ff], bit_name(bit), cname});
				} else if (!foreign.empty() || external) {
					std::string srcs = foreign.empty() ? "(external)" : join_domains(foreign);
					if (cls.empty()) {
						// cdc10: per bit, not per cell (see arst_leaf_domains)
						bool port = false;
						std::set<int> pf;
						for (int d : arst_leaf_domains(bit, port))
							if (d != d_ff && family_of(d) != family_of(d_ff))
								pf.insert(d);
						if (!pf.empty())
							// launched by another clock and not synchronized:
							// deassertion lands at an arbitrary point of this clock
							findings.push_back({"ERROR", "reset-unsync-foreign", join_domains(pf),
									domain_names[d_ff], bit_name(bit), cname});
						else if (external || port)
							findings.push_back({"WARNING", "reset-cdc", "(external)",
									domain_names[d_ff], bit_name(bit), cname});
						// else: the foreign domain came from another bit of a
						// wide cell; this bit is own-domain, no finding
					} else
						findings.push_back({"OK", cls, srcs,
								domain_names[d_ff], bit_name(bit), cname});
				} else if (cls == "reset-sync-deassert") {
					// same-domain async reset, but generated by a reset
					// synchronizer tail: deassertion is sequenced
					findings.push_back({"OK", cls, "(synchronized)",
							domain_names[d_ff], bit_name(bit), cname});
				}
			}
		}

		std::map<std::pair<int, std::set<int>>, std::vector<int>> groups;
		for (int i = 0; i < GetSize(crossings); i++)
			groups[std::make_pair(crossings[i].dst, crossings[i].srcs)].push_back(i);

		for (auto &g : groups) {
			// partition: unsynchronized members are errors (a multi-bit
			// unsynchronized group is a bus); synchronized members go
			// through the reconvergence/Gray split below
			std::vector<int> unsynced, synced;
			for (int i : g.second)
				(crossings[i].synced ? synced : unsynced).push_back(i);
			// qd: clean synchronizer outputs (stage >= 2) into this
			// destination domain from exactly this group's source domains
			pool<SigBit> sync_outs;
			for (auto &sc : crossings) {
				if (!sc.synced || sc.fanout || sc.comb || sc.dst != g.first.first || sc.srcs != g.first.second)
					continue;
				auto chain = sync_chain(sc.ffcell, sc.qidx, sc.dst);
				for (int k = 1; k < GetSize(chain); k++) {
					FfData cf(nullptr, chain[k].first);
					sync_outs.insert(sigmap(cf.sig_q[chain[k].second]));
				}
			}
			for (int i : unsynced) {
				Crossing &c = crossings[i];
				std::string sev = "ERROR";
				std::string cls = GetSize(unsynced) > 1 ?
						"unsynchronized-bus" : "unsynchronized-bit";
				std::string oblig;
				SigBit qen;
				SigSpec qsrc;
				bool qinv = false, qcone = false;
				if (!async_declared(c.srcs, c.dst) && qd_split(c, qen, qinv, qsrc, qcone) &&
						qd_enable_ok(qen, c.dst, sync_outs, qcone ? 2 : 0)) {
					// shape only: stays an ERROR until the obligation is proved
					cls = "qualified-data-unproved";
					auto key = std::make_tuple(c.ffcell, qen, qinv);
					auto it = qd_index.find(key);
					if (it == qd_index.end()) {
						FfData cf(nullptr, c.ffcell);
						QdObligation o;
						o.name = stringf("cdc_qd_%d", qd_count++);
						o.clk = sigmap(cf.sig_clk[0]);
						o.pol_clk = cf.pol_clk;
						o.en = qen;
						o.en_inv = qinv;
						o.cone = qcone;
						if (cf.has_arst && GetSize(cf.sig_arst) == 1) {
							o.has_arst = true;
							o.pol_arst = cf.pol_arst;
							o.arst = sigmap(cf.sig_arst[0]);
						}
						o.sd = *c.srcs.begin();
						o.dd = c.dst;
						if (!qd_en_inputs.empty()) {
							pool<std::string> names;
							for (auto ib : qd_en_inputs)
								names.insert(log_id(ib.wire->name));
							std::vector<std::string> nv(names.begin(), names.end());
							std::sort(nv.begin(), nv.end());
							std::string nl;
							for (auto &n : nv)
								nl += (nl.empty() ? "" : ", ") + n;
							log_warning("cdc: module %s: FIFO read %s: enable depends on input port(s) %s, assumed launched by the %s clock (not checked).\n",
									log_id(module), o.name.c_str(), nl.c_str(), domain_names[c.dst].c_str());
						}
						it = qd_index.emplace(key, GetSize(qd_obligs)).first;
						qd_obligs.push_back(o);
					}
					if (qd_obligs[it->second].cone != qcone)
						qd_obligs[it->second].dropped = true;	// mixed shapes: not handled
					{
						// consumer logic: many captured bits read the same
						// multiplexer outputs; keep each data bit once
						auto &os = qd_obligs[it->second].src;
						pool<SigBit> have(os.begin(), os.end());
						for (auto qb : qsrc)
							if (have.insert(qb).second)
								os.append(qb);
					}
					oblig = qd_obligs[it->second].name;
				}
				// SDC pairing: a crossing the constraints declared
				// asynchronous is the designer's waiver -- keep it
				// visible but downgrade to a warning
				if (async_declared(c.srcs, c.dst)) {
					sev = "WARNING";
					cls = "async-declared";
				}
				findings.push_back({sev, cls, join_domains(c.srcs),
						domain_names[c.dst], c.bit, c.cell, "", oblig});
			}
			// synced members reported as sync-fanout / comb-before-sync:
			// a Gray word that lost one of them is not read coherently
			std::vector<Crossing> dropped;
			{
				std::vector<int> keep;
				for (int i : synced) {
					Crossing &c = crossings[i];
					if (c.fanout || c.comb)
						dropped.push_back(c);
					if (c.fanout)
						findings.push_back({"ERROR", "sync-fanout", join_domains(c.srcs),
								domain_names[c.dst], c.bit, c.cell});
					else if (c.comb)
						findings.push_back({"WARNING", "comb-before-sync", join_domains(c.srcs),
								domain_names[c.dst], c.bit, c.cell});
					else
						keep.push_back(i);
				}
				synced = keep;
			}
			if (synced.empty())
				continue;
			if (GetSize(synced) == 1) {
				// a lone synchronized member (of a mixed group) is an
				// independent synchronizer
				lone_sync(crossings[synced.front()]);
				continue;
			}
			{
				// Reconvergence split: a synced crossing whose forward cone
				// shares no comb cell and no sink FF with its group
				// siblings is an independent synchronizer, not part of a
				// bus -- promote it to OK.  Bits whose cones merge stay a
				// synced-bus WARNING unless the component structurally is
				// a Gray-coded bus, which upgrades to OK gray-bus.
				int n = GetSize(synced);
				std::vector<int> parent(n);
				for (int i = 0; i < n; i++)
					parent[i] = i;
				std::function<int(int)> find = [&](int x) {
					while (parent[x] != x) {
						parent[x] = parent[parent[x]];
						x = parent[x];
					}
					return x;
				};
				std::vector<pool<Cell *>> comb(n), comb_tail(n);
				std::vector<pool<std::pair<Cell *, int>>> sinks(n);
				for (int a = 0; a < n; a++) {
					q_cone(crossings[synced[a]].ffcell, crossings[synced[a]].qidx, comb[a], sinks[a]);
					// the reconvergence that makes a synced group a bus
					// (Gray decoder chain, full/empty EQ compare) usually
					// sits on the synchronizer TAIL side, not on the
					// crossing FF: a plain vector synchronizer's tail
					// cones are bit-disjoint, while Gray/eq-reconverged
					// tails share comb cells
					pool<std::pair<Cell *, int>> tail_sinks;
					auto chain = sync_chain(crossings[synced[a]].ffcell,
							crossings[synced[a]].qidx, g.first.first);
					q_cone(chain.back().first, chain.back().second,
							comb_tail[a], tail_sinks);
				}
				// a word launched by one source register is one bus even
				// when its bits' cones never meet inside this module (they
				// meet in the consumer: CV-2 mb_bus_2ff, 2026-11-23), and
				// whether its bits land in one destination register or in
				// per-bit synchronizer instances (a generate loop of sync
				// cells, separate always blocks: cv2b, 2026-11-24).  Bits of
				// one source vector that are really independent flags stay
				// a WARNING: conservative, never a false OK.
				auto src_ff = [&](int a) -> Cell * {
					auto dit = drivers.find(crossings[synced[a]].dbit);
					if (dit == drivers.end() || !dit->second.first->is_builtin_ff())
						return nullptr;
					return dit->second.first;
				};
				auto share = [&](int a, int b) {
					if (src_ff(a) != nullptr && src_ff(a) == src_ff(b))
						return true;
					for (Cell *c : comb[a])
						if (comb[b].count(c))
							return true;
					for (auto &c : sinks[a])
						if (sinks[b].count(c))
							return true;
					for (Cell *c : comb_tail[a])
						if (comb_tail[b].count(c))
							return true;
					return false;
				};
				for (int a = 0; a < n; a++)
					for (int b = a + 1; b < n; b++)
						if (share(a, b))
							parent[find(a)] = find(b);
				std::map<int, std::vector<int>> comps;
				for (int a = 0; a < n; a++)
					comps[find(a)].push_back(a);
				// Gray recognition applies only to merged components; a
				// recognized Gray bus needs the bin->gray $xor encoder on
				// the source side and, on the destination side, either the
				// prefix-XOR decoder chain or an EQ-compare against a local
				// Gray-coded vector (FIFO full/empty style, possibly with
				// per-bit polarity on the synced operand) -- or no
				// destination logic combining the bits at all (cdc12,
				// 2026-12-02): a word read as is (q_b <= s2_b) is the old or
				// the new code once the step proof holds.  Logic that
				// combines the bits must be the decoder shape, since a
				// decode mixing stages (bits sampled in different
				// destination cycles) is not a code word.
				std::map<int, bool> comp_gray, comp_step;
				for (auto &it : comps) {
					if (GetSize(it.second) < 2)
						continue;
					std::vector<Crossing> comp;
					for (int a : it.second)
						comp.push_back(crossings[synced[a]]);
					std::sort(comp.begin(), comp.end(), [](const Crossing &x, const Crossing &y) {
						if (x.ffcell->name != y.ffcell->name)
							return x.ffcell->name < y.ffcell->name;
						return x.qidx < y.qidx;
					});
					// read as is: no destination comb cell takes two of the
					// word's synced bits (a stage-mixing or partial decode
					// combines them and must match the decoder shape)
					bool as_is = true;
					for (int x = 0; x < GetSize(it.second) && as_is; x++)
						for (int y = x + 1; y < GetSize(it.second) && as_is; y++)
							for (Cell *cc : comb_tail[it.second[x]])
								if (comb_tail[it.second[y]].count(cc)) {
									as_is = false;
									break;
								}
					comp_gray[it.first] = (gray_encoder(comp) && (as_is || gray_decoder(comp))) || eq_gray_compare(comp);
					// a dropped member of the same word (same launch
					// register, or one that extends the encoder run) means
					// the destination mixes stages or glitchy bits into
					// the word: no gray-bus OK for the rest of it
					for (auto &d : dropped) {
						if (!comp_gray[it.first])
							break;
						auto dd = drivers.find(d.dbit);
						Cell *dsrc = (dd != drivers.end() && dd->second.first->is_builtin_ff()) ? dd->second.first : nullptr;
						bool same = false;
						for (auto &c : comp) {
							auto cd = drivers.find(c.dbit);
							if (dsrc != nullptr && cd != drivers.end() && cd->second.first == dsrc)
								same = true;
						}
						if (!same) {
							std::vector<Crossing> ext = comp;
							ext.push_back(d);
							std::sort(ext.begin(), ext.end(), [](const Crossing &x, const Crossing &y) {
								if (x.ffcell->name != y.ffcell->name)
									return x.ffcell->name < y.ffcell->name;
								return x.qidx < y.qidx;
							});
							same = gray_encoder(ext);
						}
						if (same)
							comp_gray[it.first] = false;
					}
					if (comp_gray[it.first]) {
						std::vector<SigBit> dbits, wbits;
						for (auto &c : comp)
							dbits.push_back(c.dbit);
						comp_step[it.first] = gray_encoder(dbits, -1, &wbits) && gray_step_ok(wbits, &dbits);
					}
				}
				for (int a = 0; a < n; a++) {
					Crossing &c = crossings[synced[a]];
					bool lone = GetSize(comps[find(a)]) == 1;
					std::string sev = "WARNING", cls = "synced-bus";
					if (lone) {
						lone_sync(c);
						continue;
					} else if (comp_gray[find(a)]) {
						// Gray shape is not Gray behaviour: OK only once
						// the encoded vector is proved to step by one
						sev = comp_step[find(a)] ? "OK" : "WARNING";
						cls = comp_step[find(a)] ? "gray-bus" : "gray-bus-unverified";
					}
					findings.push_back({sev, cls, join_domains(c.srcs), domain_names[c.dst], c.bit, c.cell});
				}
			}
		}

		// FIFO reads (fifo, 2026-11-30): the interleaved proof model samples
		// a multi-bit pointer coherently (no metastability), so the read
		// obligation alone would pass a binary pointer or a first-stage
		// compare.  A FIFO read stays a candidate only if every other
		// crossing between its two domains, in either direction, came out
		// OK (reset-cdc and other qualified-data candidates aside);
		// otherwise it reverts to a plain unsynchronized crossing.
		for (auto &o : qd_obligs) {
			if (!o.cone || o.dropped)
				continue;
			std::string a = domain_names[o.sd], b = domain_names[o.dd];
			for (auto &f : findings) {
				if (f.severity == "OK" || !f.obligation.empty() || f.cls.compare(0, 6, "reset-") == 0)
					continue;
				if ((f.src == a && f.dst == b) || (f.src == b && f.dst == a)) {
					log("  FIFO read %s not a candidate: %s %s on %s (%s -> %s)\n", o.name.c_str(),
							f.severity.c_str(), f.cls.c_str(), f.bit.c_str(), f.src.c_str(), f.dst.c_str());
					o.dropped = true;
					break;
				}
			}
		}
		for (auto &o : qd_obligs)
			if (o.dropped) {
				int n = 0;
				for (auto &f : findings)
					if (f.obligation == o.name)
						n++;
				for (auto &f : findings)
					if (f.obligation == o.name) {
						f.cls = n > 1 ? "unsynchronized-bus" : "unsynchronized-bit";
						f.obligation = "";
					}
			}

		std::sort(findings.begin(), findings.end(), [](const CdcFinding &a, const CdcFinding &b) {
			if (a.cell != b.cell)
				return a.cell < b.cell;
			if (a.bit != b.bit)
				return a.bit < b.bit;
			return a.cls < b.cls;
		});
	}

	void run(Design *design)
	{
		build_maps();
		infer_domains();
		propagate();
		analyze_clock_network();
		if (design)
			load_sdc(design);

		for (auto &it : domains) {
			if (it.first.wire && it.second.size() > 1) {
				num_crossing_nets++;
				log_debug("cdc: module %s: crossing net %s (domains:", log_id(module->name), bit_name(it.first).c_str());
				for (int d : it.second)
					log_debug(" %s", domain_names[d].c_str());
				log_debug(")\n");
			}
		}

		find_crossings();
		report_unanalyzed(design);
		if (want_obligations)
			qd_emit();
	}

	// (e) everything the structural analysis skips, said once per module
	void report_unanalyzed(Design *design)
	{
		int latches = 0, mems = 0, subs = 0, noclk = 0;
		for (auto cell : module->cells()) {
			if (cell->type.in(ID($dlatch), ID($adlatch), ID($dlatchsr), ID($dl)) ||
					cell->type.begins_with("$_DLATCH"))
				latches++;
			else if (cell->is_builtin_ff()) {
				FfData ff(nullptr, cell);
				if (!ff.has_clk || GetSize(ff.sig_clk) != 1)
					noclk++;
			} else if (cell->is_mem_cell())
				mems++;
			else if (design && design->module(cell->type) != nullptr)
				subs++;
		}
		// CV-1/CV-2 (2026-11-23): every skip is also a finding, so a -json
		// consumer cannot read "not analyzed" as "clean"
		auto skip = [&](const char *sev, const char *cls, int n) {
			findings.push_back({sev, cls, "", "", stringf("%d", n), ""});
		};
		if (latches) {
			log_warning("cdc: module %s: %d latch(es) not analyzed: crossings through latches are not reported.\n", log_id(module), latches);
			skip("WARNING", "unanalyzed-latch", latches);
		}
		if (mems) {
			log_warning("cdc: module %s: %d memory cell(s) not analyzed: run memory_map before cdc.\n", log_id(module), mems);
			skip("ERROR", "unanalyzed-memory", mems);
		}
		if (subs) {
			log_warning("cdc: module %s: %d submodule instance(s): crossings into or out of them are not analyzed; run flatten before cdc.\n", log_id(module), subs);
			skip("ERROR", "unanalyzed-hierarchy", subs);
		}
		if (noclk) {
			log_warning("cdc: module %s: %d flip-flop(s) without a single clock bit ($ff/global-clock or multi-bit clock) not analyzed.\n", log_id(module), noclk);
			skip("WARNING", "unanalyzed-ff", noclk);
		}
		// input ports reaching FF data inputs: no launch domain is known
		// (an SDC set_input_delay -clock is stored but not used)
		pool<std::string> ports;
		for (auto cell : module->cells()) {
			if (!cell->is_builtin_ff())
				continue;
			FfData ff(nullptr, cell);
			if (!ff.has_clk)
				continue;
			pool<SigBit> seen;
			std::vector<SigBit> work;
			for (auto b : sigmap(ff.sig_d))
				if (b.wire && seen.insert(b).second)
					work.push_back(b);
			while (!work.empty() && GetSize(seen) < 512) {
				SigBit b = work.back();
				work.pop_back();
				if (b.wire->port_input && !clk_domains.count(b)) {
					ports.insert(b.wire->name.unescape());
					continue;
				}
				auto dit = drivers.find(b);
				if (dit == drivers.end() || dit->second.first->is_builtin_ff())
					continue;
				for (auto &conn : dit->second.first->connections())
					if (dit->second.first->input(conn.first))
						for (auto ib : sigmap(conn.second))
							if (ib.wire && seen.insert(ib).second)
								work.push_back(ib);
			}
		}
		if (!ports.empty()) {
			std::vector<std::string> v(ports.begin(), ports.end());
			std::sort(v.begin(), v.end());
			std::string list;
			for (int i = 0; i < GetSize(v) && i < 4; i++)
				list += (list.empty() ? "" : ", ") + v[i];
			if (GetSize(v) > 4)
				list += stringf(", ... (%d total)", GetSize(v));
			log_warning("cdc: module %s: input port(s) %s reach flip-flop data inputs with no known launch clock: those paths are not checked.\n",
					log_id(module), list.c_str());
			for (auto &pn : v)
				findings.push_back({"UNANALYZED", "unanalyzed-input", "(external)", "", pn, ""});
		}
		if (bound_hits) {
			log_warning("cdc: module %s: %d bounded search(es) gave up; their findings take the conservative answer.\n", log_id(module), bound_hits);
			skip("WARNING", "search-bound", bound_hits);
		}
	}
};

struct CdcPass : public Pass {
	CdcPass() : Pass("cdc", "structural clock-domain crossing analysis") { }
	bool formatted_help() override {
		auto *help = PrettyHelp::get_current();
		help->set_group("passes/status");
		return false;
	}
	void help() override
	{
		//   |---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|
		log("\n");
		log("    cdc [options] [selection]\n");
		log("\n");
		log("This command performs a structural clock-domain crossing (CDC) analysis of\n");
		log("the selected modules. The design must be prepared first: run 'proc' (usually\n");
		log("followed by 'opt_clean') before this pass. A selected module that still\n");
		log("contains processes is a fatal error.  The analysis is per module and does\n");
		log("not look through latches or memories: run 'flatten' and 'memory_map' first.\n");
		log("What a module leaves unanalyzed (latches, memory cells, submodule\n");
		log("instances, flip-flops without a single clock bit, input ports that reach\n");
		log("flip-flops with no known launch clock, bounded searches that gave up) is\n");
		log("reported as a warning, never silently.\n");
		log("\n");
		log("Clock domains are inferred from the clock pins of all flip-flop cells in\n");
		log("each module; a top-level input port driving FF clock pins becomes a clock\n");
		log("domain named after that port. The domains of all other signals are computed\n");
		log("by propagating domain tags through combinatorial cells to a fixpoint. Nets\n");
		log("on which multiple domains mix are recorded as crossing nets (see the debug\n");
		log("log with 'yosys -g' or the 'debug' command).\n");
		log("\n");
		log("A flip-flop whose data input carries a domain other than the flip-flop's\n");
		log("own clock domain is reported as a crossing, classified as follows:\n");
		log("\n");
		log("  - synchronizer-2ff   (OK)      crossing followed by a 2+ stage chain of\n");
		log("                                 same-domain flip-flops (Q feeding next D),\n");
		log("                                 launched from a flip-flop Q, first stage\n");
		log("                                 read only by the second stage; a stage\n");
		log("                                 may have a synchronous reset (a $mux with\n");
		log("                                 a constant leg whose select is in the\n");
		log("                                 stage's domain or a primary input)\n");
		log("  - pulse-launch       (WARNING) a lone synchronizer whose launch flop\n");
		log("                                 provably carries a one-cycle pulse (it can\n");
		log("                                 be 1 and its next state is 0 whenever it\n");
		log("                                 is 1): a slower destination clock never\n");
		log("                                 samples it. -obligations adds cdc_hold_<n>\n");
		log("                                 (stage 1 holds the old level whenever the\n");
		log("                                 launch flop changes); cdc_prove.py reports\n");
		log("                                 OK pulse-held when it proves. No claim for\n");
		log("                                 an async-reset launch flop\n");
		log("  - sync-fanout      (ERROR)   the first (metastable) synchronizer stage\n");
		log("                                 also feeds logic or a port\n");
		log("  - comb-before-sync   (WARNING) the synchronized net is combinational\n");
		log("                                 logic, not a launch flop's Q: it can\n");
		log("                                 glitch, and the glitch is what gets sampled\n");
		log("  - same-clock-family  (OK)      crossing between domains derived from one\n");
		log("                                 clock (e.g. a divide-by-2 generated clock):\n");
		log("                                 synchronous, not a metastability risk\n");
		log("  - generated-clock    (OK)      domain clock derived from a parent domain\n");
		log("                                 without combinatorial gating (divider FF)\n");
		log("  - clock-gate-icg     (OK)      gated clock whose enable cone holds a latch\n");
		log("  - clock-gate-reg     (WARNING) enable held only by registers: combinational\n");
		log("                                 clock ANDing can still emit runt pulses\n");
		log("  - clock-gating-glitch (ERROR)  enable asynchronous to the parent clock or\n");
		log("                                 never registered/latched: glitch hazard\n");
		log("  - clock-mux          (WARNING) domain clock muxed from multiple parent\n");
		log("                                 clocks: asynchronous to every one of them\n");
		log("                                 (it joins no parent's clock family)\n");
		log("  - clock-gating-ambiguous (WARNING) a clock gate with two input ports that\n");
		log("                                 both look like clocks by name: which one is\n");
		log("                                 the enable cannot be decided structurally\n");
		log("  - reset-sync-stage   (OK)      the flop belongs to a >=2-stage reset\n");
		log("                                 synchronizer chain (async assert, the\n");
		log("                                 chain synchronizes the deassertion): head\n");
		log("                                 D tied to c, every stage resets to !c\n");
		log("  - reset-sync-deassert (OK)     async reset driven by a reset synchronizer\n");
		log("                                 tail in the destination domain\n");
		log("  - reset-sync-oneflop (ERROR)   async reset driven (through inverters) by\n");
		log("                                 a single same-domain flop with D tied to c,\n");
		log("                                 reset to !c by a foreign or external reset:\n");
		log("                                 a one-stage reset synchronizer, or a 2+\n");
		log("                                 chain tapped at its first stage\n");
		log("  - reset-glitch       (ERROR)   async reset decoded combinationally from 2+\n");
		log("                                 flop bits launched by one clock: the decode\n");
		log("                                 can glitch and the glitch resets at once\n");
		log("                                 (checked before any reset-sync OK)\n");
		log("  - gray-bus           (OK)      synced bus whose bits are Gray-coded:\n");
		log("                                 bin->gray $xor encoder in the source\n");
		log("                                 domain, and in the destination domain either\n");
		log("                                 a prefix-XOR decoder chain over all synced\n");
		log("                                 bits, an $eq compare against a local\n");
		log("                                 Gray-coded vector (FIFO full/empty style), or\n");
		log("                                 no logic combining the synced bits (the word\n");
		log("                                 read as is); a synced bit of the word lost to\n");
		log("                                 sync-fanout/comb-before-sync voids it; and SAT\n");
		log("                                 proves the encoded binary register steps by\n");
		log("                                 +1/-1 or holds (one Gray bit per clock)\n");
		log("  - gray-bus-unverified (WARNING) Gray-shaped bus whose one-bit-per-clock\n");
		log("                                 step could not be proved\n");
		log("  - unsynchronized-bit (ERROR)   single-bit crossing without a synchronizer\n");
		log("  - qualified-data-unproved (ERROR) a data crossing whose capture flop holds\n");
		log("                                 unless an enable built only from destination\n");
		log("                                 flops, including a synchronizer output from\n");
		log("                                 the data's source domain, is set (handshake /\n");
		log("                                 MCP shape), or an async-FIFO read: the\n");
		log("                                 captured word is a read multiplexer over\n");
		log("                                 source-domain storage flops addressed by\n");
		log("                                 destination flops, the enable may pass\n");
		log("                                 through registered destination flags (a\n");
		log("                                 primary input in it, e.g. a read request, is\n");
		log("                                 assumed launched by the destination clock,\n");
		log("                                 with a warning; the proof leaves it free), and\n");
		log("                                 every other crossing between the two\n");
		log("                                 domains (both ways) must be OK (a binary or\n");
		log("                                 unverified Gray pointer reverts it to\n");
		log("                                 unsynchronized-bus).  The shape is not proof:\n");
		log("                                 data stability is an obligation (-obligations).\n");
		log("  - async-declared     (WARNING) unsynchronized crossing between clocks\n");
		log("                                 declared asynchronous or false-pathed via\n");
		log("                                 read_sdc constraints: waived, kept visible\n");
		log("  - synced-bus         (WARNING) all bits of a multi-bit crossing use 2+\n");
		log("                                 stage synchronizers; check Gray coding or\n");
		log("                                 handshake coherence between the domains\n");
		log("                                 (bits launched by one source register are\n");
		log("                                 one bus even if they never reconverge here\n");
		log("                                 or use separate synchronizer instances)\n");
		log("\n");
		log("What the analysis skips is reported as findings too (bit = count or port):\n");
		log("  - unanalyzed-hierarchy (ERROR)  submodule instances: run flatten first\n");
		log("  - unanalyzed-memory  (ERROR)    memory cells: run memory_map first\n");
		log("  - unanalyzed-latch   (WARNING)  latches (crossings through them unchecked)\n");
		log("  - unanalyzed-ff      (WARNING)  FFs without a single clock bit\n");
		log("  - search-bound       (WARNING)  bounded searches that gave up\n");
		log("  - unanalyzed-input   (UNANALYZED) input port reaching FF data with no\n");
		log("                                 known launch clock\n");
		log("  - unsynchronized-bus (ERROR)   a multi-bit crossing with unsynchronized bits\n");
		log("  - reset-unsync-foreign (ERROR) asynchronous reset launched (per bit, through\n");
		log("                                 combinational logic) by a flop of another\n");
		log("                                 clock domain, with no reset synchronizer in\n");
		log("                                 the destination domain: deassertion lands at\n");
		log("                                 an arbitrary point of the destination clock\n");
		log("  - reset-cdc          (WARNING) asynchronous reset driven from an external\n");
		log("                                 input port whose deassertion is not\n");
		log("                                 synchronized in the destination domain (the\n");
		log("                                 port may already be synchronous to it)\n");
		log("\n");
		log("Each domain's clock net is traced back through the driver graph to the\n");
		log("domain(s) it derives from (register dividers, gated clocks, clock muxes),\n");
		log("and a clock family (ultimate root domain) is derived.  Crossings between\n");
		log("domains of one family are reported OK same-clock-family instead of being\n");
		log("treated as asynchronous.  Gated clocks are additionally classified by\n");
		log("their enable's holding structure (see the class list above).\n");
		log("\n");
		log("Clock enable and synchronous reset inputs are checked like data inputs.\n");
		log("Findings are printed as a table and counted in a final summary; the pass\n");
		log("never aborts on findings.\n");
		log("\n");
		log("If the design carries constraints from the read_sdc pass (scratchpad key\n");
		log("sdc.json), clock targets are mapped onto the domain names and crossings\n");
		log("between clocks declared asynchronous (set_clock_groups -asynchronous) or\n");
		log("connected by set_false_path are paired with the declaration: unsynchronized\n");
		log("ERRORs downgrade to WARNING async-declared.  Synchronized crossings,\n");
		log("reset findings, and clock-network findings are unaffected.\n");
		log("\n");
		log("Options:\n");
		log("\n");
		log("    -obligations\n");
		log("        for each qualified-data candidate (see the class list) add to the module a\n");
		log("        global-clock monitor and an $assert cdc_qd_<n> (attribute\n");
		log("        cdc_obligation): when the capture clock edges with the enable set,\n");
		log("        the source word has not changed in the two steps before.  Prove it\n");
		log("        on the clk2fflogic model; only a proof makes the crossing safe.\n");
		log("\n");
		log("    -reset-quiet\n");
		log("        with -obligations: tie every primary input that drives a flop reset\n");
		log("        to its inactive level and start the flops it resets at their reset\n");
		log("        value (out of reset, never reset again).  Without it the resets stay\n");
		log("        free, but those flops still start at their reset value (power-on reset).\n");
		log("        This changes the design (proof use only).  Proving the obligations\n");
		log("        both without and with it separates a protocol bug from a reset that\n");
		log("        aborts a transfer (conformance/cdc_prove.py does both).\n");
		log("\n");
		log("    -json <file>\n");
		log("        write all findings to the given file as a JSON array of objects\n");
		log("        with the fields 'severity', 'class', 'src', 'dst', 'bit',\n");
		log("        'cell' and 'module'.\n");
		log("\n");
	}
	void execute(std::vector<std::string> args, RTLIL::Design *design) override
	{
		std::string json_file;
		bool obligations = false, reset_quiet = false;

		size_t argidx;
		for (argidx = 1; argidx < args.size(); argidx++) {
			if (args[argidx] == "-json" && argidx + 1 < args.size()) {
				json_file = args[++argidx];
				continue;
			}
			if (args[argidx] == "-obligations") {
				obligations = true;
				continue;
			}
			if (args[argidx] == "-reset-quiet") {
				reset_quiet = true;
				continue;
			}
			break;
		}
		extra_args(args, argidx, design);

		log_header(design, "Executing CDC pass (structural clock-domain crossing analysis).\n");

		std::vector<CdcFinding> all_findings;
		int total = 0, num_errors = 0, num_warnings = 0, num_ok = 0, num_unanalyzed = 0, num_nets = 0;

		for (auto module : design->selected_whole_modules_warn())
		{
			if (!module->processes.empty())
				log_error("Module %s still contains processes. Run 'proc' before 'cdc'.\n", module);

			CdcAnalyzer analyzer(module);
			analyzer.want_obligations = obligations;
			analyzer.want_reset_quiet = reset_quiet;
			analyzer.run(design);

			num_nets += analyzer.num_crossing_nets;

			log("Analyzing module %s:", module);
			if (analyzer.domain_names.empty()) {
				log(" no clock domains found");
			} else {
				log(" clock domains:");
				for (auto &name : analyzer.domain_names)
					log(" %s", name);
			}
			log("\n");

			for (auto &f : analyzer.findings) {
				log("  %-9s %-22s %s -> %s, bit %s (ff %s)%s\n",
						(f.severity + ":").c_str(), f.cls.c_str(), f.src.c_str(), f.dst.c_str(),
						f.bit.c_str(), f.cell.c_str(),
						f.obligation.empty() ? "" : stringf(" [obligation %s]", f.obligation.c_str()).c_str());
				f.module = log_id(module);
				all_findings.push_back(f);
				total++;
				if (f.severity == "ERROR")
					num_errors++;
				else if (f.severity == "WARNING")
					num_warnings++;
				else if (f.severity == "UNANALYZED")
					num_unanalyzed++;
				else
					num_ok++;
			}
		}

		log("%d findings: %d errors, %d warnings, %d ok, %d unanalyzed.\n", total, num_errors, num_warnings, num_ok, num_unanalyzed);
		if (num_nets)
			log_debug("cdc: %d multi-domain crossing nets recorded.\n", num_nets);

		if (!json_file.empty()) {
			json11::Json::array arr;
			for (auto &f : all_findings) {
				json11::Json::object o{
					{"severity", f.severity},
					{"class", f.cls},
					{"src", f.src},
					{"dst", f.dst},
					{"bit", f.bit},
					{"cell", f.cell},
					{"module", f.module},
				};
				if (!f.obligation.empty())
					o["obligation"] = f.obligation;
				arr.push_back(o);
			}
			std::string out = json11::Json(arr).dump();
			FILE *fp = fopen(json_file.c_str(), "wt");
			if (fp == nullptr)
				log_error("Can't open JSON output file `%s'.\n", json_file);
			fwrite(out.data(), 1, out.size(), fp);
			fclose(fp);
			log("Wrote %d findings to `%s'.\n", GetSize(arr), json_file);
		}
	}
} CdcPass;

PRIVATE_NAMESPACE_END
