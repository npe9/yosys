/*
 *  yosys -- Yosys Open SYnthesis Suite
 *
 *  Copyright (C) 2012  Claire Xenia Wolf <claire@yosyshq.com>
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

#include "kernel/register.h"
#include "kernel/sigtools.h"
#include "kernel/log.h"
#include "kernel/celltypes.h"
#include "kernel/consteval.h"
#include <stdlib.h>
#include <stdio.h>

USING_YOSYS_NAMESPACE
PRIVATE_NAMESPACE_BEGIN

// time0 has the values the init rules of the module gave so far: the
// declaration initializer is dropped for a register an initial block writes,
// so two values come from two initial blocks, whose order is not defined
// (IEEE 1800-2017 4.7)
void proc_init(RTLIL::Module *mod, SigMap &sigmap, RTLIL::Process *proc, dict<RTLIL::SigBit, RTLIL::State> &time0)
{
	for (auto &sync : proc->syncs)
		if (sync->type == RTLIL::SyncType::STi)
		{
			log("Found init rule in `%s.%s'.\n", mod->name, proc->name);

			for (auto &action : sync->actions)
			{
				RTLIL::SigSpec lhs = action.first;
				RTLIL::SigSpec rhs = sigmap(action.second);

				if (!rhs.is_fully_const()) {
					// Non-constant initial values arise from simulation-only
					// code (e.g. `int i = 0; initial i++;` collapses to an
					// init rule of i+1). The init attribute cannot represent
					// them; skip instead of aborting so such code elaborates.
					// fe218: the variable then starts from its init
					// attribute (or a free/zero init), not the value
					// the initial block computed: a degradation
					log_warning("[sv_degraded] Skipping non-constant init value for %s: %s\n", log_signal(lhs), log_signal(rhs));
					std::string cur = mod->get_string_attribute(ID(sv_degraded));
					std::string entry = stringf("non-constant init value for %s @%s", log_signal(lhs), proc->get_src_attribute().c_str());
					mod->set_string_attribute(ID(sv_degraded), cur.empty() ? entry : cur + "; " + entry);
					continue;
				}

				int offset = 0;
				for (auto &lhs_c : lhs.chunks())
				{
					if (lhs_c.wire != nullptr)
					{
						SigSpec valuesig = rhs.extract(offset, lhs_c.width);
						if (!valuesig.is_fully_const())
							log_cmd_error("Non-const initialization value: %s = %s\n", log_signal(lhs_c), log_signal(valuesig));

						Const value = valuesig.as_const();
						Const &wireinit = lhs_c.wire->attributes[ID::init];
						if (GetSize(wireinit) < lhs_c.wire->width)
							wireinit.resize(lhs_c.wire->width, State::Sx);
						bool warned_conflict = false, race = false;
						for (int i = 0; i < lhs_c.width; i++) {
							int index = i + lhs_c.offset;
							auto t0 = time0.emplace(RTLIL::SigBit(lhs_c.wire, index), value[i]);
							race = race || t0.first->second != value[i];
							State initbit = wireinit[index];
							if (initbit != State::Sx && initbit != value[i]) {
								// Multiple time-zero sources may disagree,
								// e.g. a declaration initializer
								// (`bit a = 0;`) and a later explicit
								// `initial a = 1;`. IEEE executes the
								// declaration assignment first, so the
								// later source wins; represent that
								// instead of aborting.
								if (!warned_conflict) {
									log_warning("Overriding conflicting initialization value for %s (%s -> %s).\n",
											log_signal(lhs_c), log_signal(wireinit), log_signal(valuesig));
									warned_conflict = true;
								}
							}
							wireinit.set(index, value[i]);
						}
						log("  Set init value: %s = %s\n", log_signal(lhs_c.wire), log_signal(wireinit));
						// (a write after a delay is refused by proc_initcheck)
						if (race && !lhs_c.wire->attributes.count(ID(sv_init_late))) {
							log_warning("[sv_degraded] Initial blocks give register `%s.%s' different values at time 0; their order is not defined.\n",
									log_id(mod), log_id(lhs_c.wire));
							std::string cur = mod->get_string_attribute(ID(sv_degraded));
							std::string entry = stringf("initial blocks give %s different values @%s", log_id(lhs_c.wire), proc->get_src_attribute().c_str());
							mod->set_string_attribute(ID(sv_degraded), cur.empty() ? entry : cur + "; " + entry);
						}
					}
					offset += lhs_c.width;
				}
			}
			sync->actions.clear();
		}
}

struct ProcInitPass : public Pass {
	ProcInitPass() : Pass("proc_init", "convert initial block to init attributes") { }
	void help() override
	{
		//   |---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|
		log("\n");
		log("    proc_init [selection]\n");
		log("\n");
		log("This pass extracts the 'init' actions from processes (generated from Verilog\n");
		log("'initial' blocks) and sets the initial value to the 'init' attribute on the\n");
		log("respective wire.\n");
		log("\n");
	}
	void execute(std::vector<std::string> args, RTLIL::Design *design) override
	{
		log_header(design, "Executing PROC_INIT pass (extract init attributes).\n");

		extra_args(args, 1, design);

		for (auto mod : design->all_selected_modules()) {
			SigMap sigmap(mod);
			dict<RTLIL::SigBit, RTLIL::State> time0;
			for (auto proc : mod->selected_processes())
				proc_init(mod, sigmap, proc, time0);
		}
	}
} ProcInitPass;

static void mark_degraded(RTLIL::Module *mod, const std::string &entry)
{
	std::string cur = mod->get_string_attribute(ID(sv_degraded));
	mod->set_string_attribute(ID(sv_degraded), cur.empty() ? entry : cur + "; " + entry);
}

// Is this module the top?  Before `hierarchy' has chosen one, a module that no
// module of the design instantiates is taken for it (guessed).
static bool is_top(RTLIL::Module *mod, bool &guessed)
{
	guessed = false;
	if (mod->get_bool_attribute(ID::top) || !mod->design)
		return mod->get_bool_attribute(ID::top);
	bool chosen = false, used = false;
	for (auto m : mod->design->modules()) {
		chosen = chosen || m->get_bool_attribute(ID::top);
		for (auto c : m->cells())
			used = used || c->type == mod->name ||
					(c->type.begins_with("$paramod") && c->type.str().find("\\" + mod->name.str().substr(1) + "\\") != std::string::npos);
	}
	guessed = !chosen && !used;
	return guessed;
}

static bool bit_masked(const RTLIL::Wire *w, RTLIL::IdString attr, int i)
{
	auto it = w->attributes.find(attr);
	return it != w->attributes.end() && i < GetSize(it->second) && it->second[i] == State::S1;
}

// An initial block that reads a net at time 0 (sv_init_net, a mask on the
// $init_race wire of the read) may do so before the continuous assignment or
// port connection has updated it (IEEE 1800-2017 4.9.1, 4.9.6).  Processes are
// folded with the net's constant, so before that this marks what they write
// with such a value, or under such a condition: sv_init_net, or sv_init_port
// if the value is an input of the top, which is free.
static void mark_net_reads(RTLIL::Module *mod)
{
	bool guessed, top = is_top(mod, guessed);
	pool<RTLIL::SigBit> net_bits, port_bits;
	for (auto &conn : mod->connections())
		for (int i = 0; i < GetSize(conn.first); i++) {
			RTLIL::SigBit b = conn.first[i], from = conn.second[i];
			if (b.wire && b.wire->attributes.count(ID(sv_init_race)) && bit_masked(b.wire, ID(sv_init_net), b.offset))
				(top && from.wire && from.wire->port_input ? port_bits : net_bits).insert(b);
		}
	CellTypes ct;
	ct.setup_internals_eval();
	ct.setup_stdcells_eval();
	for (int kind = 0; kind < 2; kind++) {
		pool<RTLIL::SigBit> &bits = kind ? port_bits : net_bits;
		RTLIL::IdString attr = kind ? ID(sv_init_port) : ID(sv_init_net);
		if (bits.empty())
			continue;
		pool<RTLIL::SigBit> written;
		auto any = [&](const RTLIL::SigSpec &sig) {
			for (auto b : sig)
				if (b.wire && bits.count(b))
					return true;
			return false;
		};
		bool changed = true;
		auto add = [&](RTLIL::SigBit b) {
			if (b.wire && bits.insert(b).second)
				changed = true;
		};
		auto assign = [&](const RTLIL::SigSig &a, bool all) {
			for (int i = 0; i < GetSize(a.first); i++)
				if (all || (a.second[i].wire && bits.count(a.second[i])))
					add(a.first[i]);
		};
		std::function<void(RTLIL::CaseRule*, bool)> follow = [&](RTLIL::CaseRule *cs, bool cond) {
			for (auto &a : cs->actions)
				assign(a, cond);
			for (auto sw : cs->switches) {
				bool sel = cond || any(sw->signal);
				for (auto sub : sw->cases)
					for (auto &cmp : sub->compare)
						sel = sel || any(cmp);
				for (auto sub : sw->cases)
					follow(sub, sel);
			}
		};
		while (changed) {
			changed = false;
			for (auto &conn : mod->connections())
				assign(conn, false);
			for (auto c : mod->cells()) {
				if (!ct.cell_evaluable(c->type))
					continue;
				bool in = false;
				for (auto &p : c->connections())
					in = in || (c->input(p.first) && any(p.second));
				if (in)
					for (auto &p : c->connections())
						if (c->output(p.first))
							for (auto b : p.second)
								add(b);
			}
			for (auto &it : mod->processes) {
				follow(&it.second->root_case, false);
				for (auto sync : it.second->syncs)
					if (sync->type == RTLIL::SyncType::STa || sync->type == RTLIL::SyncType::STi)
						for (auto &a : sync->actions) {
							assign(a, false);
							for (auto b : a.first)
								if (b.wire && bits.count(b))
									written.insert(b);
						}
			}
		}
		for (auto b : written) {
			RTLIL::Const mask = b.wire->attributes.count(attr) ? b.wire->attributes.at(attr) : RTLIL::Const(State::S0, b.wire->width);
			mask.set(b.offset, State::S1);
			b.wire->attributes[attr] = mask;
		}
	}
}

// What an initial block reads at time 0 must not depend on another initial
// block, whose order is not defined (IEEE 1800-2017 4.7), nor on when a
// net follows a variable (4.9.1).  The frontend gives a direct read of a
// variable another block writes a wire of its own (sv_init_race,
// sv_init_foreign) that is connected to the variable: the model has the value
// after all blocks, one of the possible orders.  It is exact if no block changes the variable
// (sv_init_wr: the bits some block gives another value than the one before
// all blocks); else what depends on it is a degradation, and so is a read
// through nets and combinational logic.
// A check after a delay that may be zero (sv_init_nba on the cell) runs after
// the blocking assignments of time 0, so it only must not depend on a
// nonblocking one (sv_init_nba, a mask on a wire), which takes effect later
// in the time step (4.4.2).  A $memrd cell with sv_init_nba reads a word with
// a nonblocking assignment, and may come before or after it.
// The model has a check after a longer delay (sv_init_delayed) at time 0, too,
// so it must not depend on what may change after time 0: a register, the
// output of an instance, a memory with a write port.  An input of the top
// module has a free value at each time, as in the model, unless an assumption
// (of the module or of an instance) may constrain it: then it counts, too.  Any other module's input may be
// driven by the parent's registers once flattened, so it counts.  Before
// `hierarchy' has chosen the top, a module that no module of the design
// instantiates is taken for one; that is recorded (sv_init_free_inputs), and
// hierarchy and flatten refuse an instance of the module that comes later.
static void check_init_order(RTLIL::Module *mod)
{
	auto masked = bit_masked;
	pool<RTLIL::SigBit> changed, racing, foreign, nba, nets, updated_nets, port_reads;
	for (auto w : mod->wires()) {
		for (int i = 0; i < w->width; i++)
			if (masked(w, ID(sv_init_wr), i) || masked(w, ID(sv_init_nba), i)) {
				changed.insert(RTLIL::SigBit(w, i));
				if (masked(w, ID(sv_init_nba), i))
					nba.insert(RTLIL::SigBit(w, i));
			}
		if (!w->attributes.count(ID(sv_init_race))) {
			// written with what an initial block reads (mark_net_reads)
			for (int i = 0; i < w->width; i++) {
				if (masked(w, ID(sv_init_net), i))
					updated_nets.insert(RTLIL::SigBit(w, i));
				if (masked(w, ID(sv_init_port), i))
					port_reads.insert(RTLIL::SigBit(w, i));
			}
			continue;
		}
		for (int i = 0; i < w->width; i++)
			(masked(w, ID(sv_init_net), i) ? nets : masked(w, ID(sv_init_foreign), i) ? foreign : racing).insert(RTLIL::SigBit(w, i));
	}
	for (auto w : mod->wires()) {
		w->attributes.erase(ID(sv_init_wr));
		w->attributes.erase(ID(sv_init_nba));
		w->attributes.erase(ID(sv_init_foreign));
		w->attributes.erase(ID(sv_init_net));
		w->attributes.erase(ID(sv_init_port));
	}
	pool<RTLIL::Cell*> time0_checks, nba_checks, delayed_checks;
	for (auto c : mod->cells()) {
		if (c->attributes.count(ID(sv_init_nba))) {
			c->attributes.erase(ID(sv_init_nba));
			if (c->type == ID($check))
				nba_checks.insert(c);
			else
				for (auto &p : c->connections())
					if (c->output(p.first))
						for (auto b : p.second)
							if (b.wire)
								racing.insert(b);
		}
		if (c->attributes.count(ID(sv_init_time0))) {
			c->attributes.erase(ID(sv_init_time0));
			time0_checks.insert(c);
		}
		if (c->attributes.count(ID(sv_init_delayed))) {
			c->attributes.erase(ID(sv_init_delayed));
			delayed_checks.insert(c);
		}
	}
	if (changed.empty() && racing.empty() && nets.empty() && updated_nets.empty() && port_reads.empty() && delayed_checks.empty())
		return;

	bool guessed_top, top = is_top(mod, guessed_top);

	// follow the values forward through connections and combinational cells
	CellTypes ct;
	ct.setup_internals_eval();
	ct.setup_stdcells_eval();
	dict<RTLIL::SigBit, std::vector<RTLIL::SigBit>> loads, drivers;
	for (auto &conn : mod->connections())
		for (int i = 0; i < GetSize(conn.first); i++)
			if (conn.first[i].wire && conn.second[i].wire) {
				loads[conn.second[i]].push_back(conn.first[i]);
				drivers[conn.first[i]].push_back(conn.second[i]);
			}
	dict<RTLIL::SigBit, std::vector<RTLIL::Cell*>> load_cells;
	for (auto c : mod->cells())
		if (ct.cell_evaluable(c->type))
			for (auto &p : c->connections())
				if (c->input(p.first))
					for (auto b : p.second)
						if (b.wire)
							load_cells[b].push_back(c);
	// the value: the bits that depend on one of the start bits
	auto reach = [&](const pool<RTLIL::SigBit> &from) {
		pool<RTLIL::SigBit> seen;
		pool<RTLIL::Cell*> seen_cells;
		std::vector<RTLIL::SigBit> todo(from.begin(), from.end());
		auto visit = [&](RTLIL::SigBit b) {
			if (b.wire && seen.insert(b).second)
				todo.push_back(b);
		};
		for (auto b : from)
			seen.insert(b);
		while (!todo.empty()) {
			RTLIL::SigBit b = todo.back();
			todo.pop_back();
			auto it = loads.find(b);
			if (it != loads.end())
				for (auto l : it->second)
					visit(l);
			auto ci = load_cells.find(b);
			if (ci != load_cells.end())
				for (auto c : ci->second)
					if (seen_cells.insert(c).second)
						for (auto &p : c->connections())
							if (c->output(p.first))
								for (auto o : p.second)
									visit(o);
		}
		return seen;
	};
	pool<RTLIL::SigBit> after_blocks = reach(changed);
	for (auto b : foreign)
		if (after_blocks.count(b))
			racing.insert(b);
	// A read of a net at time 0 may come before its continuous assignment or
	// port connection has updated it.  An input of the top has a free value.
	pool<RTLIL::Wire*> net_writes;
	for (auto b : updated_nets)
		if (b.wire->name.isPublic())
			net_writes.insert(b.wire);
	for (auto b : nets) {
		auto it = drivers.find(b);
		bool port = it != drivers.end() && GetSize(it->second) == 1 && it->second.front().wire->port_input;
		(port && top ? port_reads : updated_nets).insert(b);
	}
	pool<RTLIL::SigBit> after_nets = reach(updated_nets), after_ports;
	if (guessed_top)
		after_ports = reach(port_reads);
	racing.insert(updated_nets.begin(), updated_nets.end());
	pool<RTLIL::SigBit> unordered = reach(racing), after_nba = reach(nba);
	auto refuse = [&](const std::string &name, const std::string &src) {
		log_warning("[sv_degraded] Initial block reads a value for `%s.%s' that depends on the order of initial blocks and net updates at time 0, which is not defined.\n",
				log_id(mod), name.c_str());
		mark_degraded(mod, stringf("time-0 value read for %s depends on the order of initial blocks @%s", name.c_str(), src.c_str()));
	};
	for (auto w : mod->wires()) {
		if (net_writes.count(w)) {
			refuse(log_id(w), w->get_src_attribute());
			continue;
		}
		if (!w->attributes.count(ID(sv_init_drv)) || w->attributes.count(ID(sv_init_late)))
			continue;
		bool hit = false;
		for (int i = 0; i < w->width && !hit; i++)
			if (masked(w, ID(sv_init_drv), i) && drivers.count(RTLIL::SigBit(w, i)))
				for (auto d : drivers.at(RTLIL::SigBit(w, i)))
					hit = hit || after_blocks.count(d);
		if (hit)
			refuse(log_id(w), w->get_src_attribute());
	}
	auto uses = [&](RTLIL::Cell *c, const pool<RTLIL::SigBit> &bits) {
		for (auto &p : c->connections())
			if (c->input(p.first))
				for (auto b : p.second)
					if (b.wire && bits.count(b))
						return true;
		return false;
	};
	if (!delayed_checks.empty()) {
		pool<std::string> written_mems;
		for (auto c : mod->cells())
			if (c->type.in(ID($memwr), ID($memwr_v2)))
				written_mems.insert(c->getParam(ID::MEMID).decode_string());
		pool<RTLIL::SigBit> varying, inputs;
		for (auto w : mod->wires())
			if (w->port_input)
				for (auto b : RTLIL::SigSpec(w))
					inputs.insert(b);
		// the input cone of each assumption, through any cell (the $sva
		// cells of a concurrent one, too)
		RTLIL::IdString sva_type("\\$sva");   // (a cell of the frontend, Y its output)
		dict<RTLIL::SigBit, RTLIL::Cell*> cell_of;
		for (auto c : mod->cells())
			for (auto &p : c->connections())
				if (c->type == sva_type ? p.first == ID::Y : c->output(p.first))
					for (auto b : p.second)
						if (b.wire)
							cell_of[b] = c;
		pool<RTLIL::SigBit> seen;
		pool<RTLIL::Cell*> seen_cells;
		std::vector<RTLIL::Cell*> todo;
		auto is_assume = [](RTLIL::Cell *c) {
			return c->type == ID($check) ? c->getParam(ID::FLAVOR).decode_string() == "assume" :
					c->type.in(ID($assume), ID($fair));
		};
		// an instance may assume on what the module drives into it (proc
		// may run before flatten); a module not read yet may, too
		pool<RTLIL::Module*> visited;
		std::function<bool(RTLIL::Cell*)> may_assume = [&](RTLIL::Cell *c) {
			if (is_assume(c))
				return true;
			if (c->type == sva_type || (c->type.begins_with("$") && !c->type.begins_with("$paramod")))
				return false;
			RTLIL::Module *m = mod->design ? mod->design->module(c->type) : nullptr;
			if (m == nullptr)
				return true;
			if (!visited.insert(m).second)
				return false;
			for (auto sub : m->cells())
				if (may_assume(sub))
					return true;
			return false;
		};
		for (auto c : mod->cells()) {
			visited.clear();
			if (may_assume(c) && seen_cells.insert(c).second)
				todo.push_back(c);
		}
		pool<RTLIL::SigBit> constrained;
		while (!todo.empty()) {
			RTLIL::Cell *c = todo.back();
			todo.pop_back();
			std::vector<RTLIL::SigBit> bits;
			for (auto &p : c->connections())
				if (!c->output(p.first))
					for (auto b : p.second)
						bits.push_back(b);
			while (!bits.empty()) {
				RTLIL::SigBit b = bits.back();
				bits.pop_back();
				if (!b.wire || !seen.insert(b).second)
					continue;
				if (inputs.count(b))
					constrained.insert(b);
				auto it = drivers.find(b);
				if (it != drivers.end())
					for (auto d : it->second)
						bits.push_back(d);
				auto ci = cell_of.find(b);
				if (ci != cell_of.end() && seen_cells.insert(ci->second).second)
					todo.push_back(ci->second);
			}
		}
		varying = top ? constrained : inputs;
		for (auto c : mod->cells()) {
			if (ct.cell_evaluable(c->type) || c->type.in(ID($anyconst), ID($allconst)) ||
					(c->type.in(ID($memrd), ID($memrd_v2)) && !written_mems.count(c->getParam(ID::MEMID).decode_string())))
				continue;
			for (auto &p : c->connections())
				if (c->output(p.first) || !c->known())
					for (auto b : p.second)
						if (b.wire)
							varying.insert(b);
		}
		pool<RTLIL::SigBit> may_change = reach(varying);
		if (guessed_top) {
			pool<RTLIL::SigBit> from_inputs = reach(inputs);
			for (auto c : delayed_checks)
				if (uses(c, from_inputs))
					mod->set_string_attribute(ID(sv_init_free_inputs), c->get_src_attribute());
		}
		for (auto c : delayed_checks)
			if (uses(c, may_change)) {
				log_warning("[sv_degraded] Assertion `%s.%s' in an initial block runs after a delay, which is dropped, and reads a value that may change after time 0.\n",
						log_id(mod), log_id(c));
				mark_degraded(mod, stringf("delay dropped before %s, which reads a value that may change after time 0 @%s", log_id(c), c->get_src_attribute().c_str()));
			}
	}
	for (auto c : mod->cells()) {
		bool is_check = c->type == ID($check);
		if (is_check && uses(c, after_ports))
			mod->set_string_attribute(ID(sv_init_free_inputs), c->get_src_attribute());
		if (nba_checks.count(c) && uses(c, after_nba)) {
			log_warning("[sv_degraded] Assertion `%s.%s' in an initial block runs after a delay that may be zero and reads a variable with a nonblocking assignment at time 0, which takes effect later.\n",
					log_id(mod), log_id(c));
			mark_degraded(mod, stringf("value of a nonblocking assignment at time 0 read after a delay that may be zero for %s @%s", log_id(c), c->get_src_attribute().c_str()));
			continue;
		}
		if ((is_check && uses(c, unordered)) ||
				((time0_checks.count(c) || (c->type.in(ID($meminit), ID($meminit_v2)) && !c->attributes.count(ID(sv_init_late)))) &&
				(uses(c, after_blocks) || uses(c, after_nets))))
			refuse(is_check ? log_id(c) : RTLIL::unescape_id(c->getParam(ID::MEMID).decode_string()), c->get_src_attribute());
	}
}

// fe218: the wires an initial block drives through an `always' sync rule
// (sv_init_drv, a per-bit mask set by the frontend) are continuous drivers after proc.
// That is exact for a value constant at time 0 only: `initial v = w;'
// would make v follow w, and a second time-0 source (a declaration
// initializer, another initial block) is a second driver that folding
// resolves to either one.  After folding, each driver of a marked bit is
// followed through connections: a single driver must be a constant or a
// free time-0 constant ($anyconst/$allconst, a settled memory read);
// several drivers must all be the same constant (the order of initial blocks
// is not defined, IEEE 1800-2017 4.7).  Anything else is a degradation, and so is a write after a
// delay (sv_init_late, a per-bit mask on a wire, a flag on a $meminit cell):
// the delay is dropped, so the model has the late value at time 0, or never.
struct ProcInitCheckPass : public Pass {
	ProcInitCheckPass() : Pass("proc_initcheck", "check initial-block drivers") { }
	void help() override
	{
		log("\n");
		log("    proc_initcheck [-nets | -order] [selection]\n");
		log("\n");
		log("This pass checks the wires an initial block drives continuously (attribute\n");
		log("sv_init_drv): each must be driven by a time-0 constant ($anyconst counts when\n");
		log("it is the only driver).  A module with a wire that is not is marked\n");
		log("(* sv_degraded *), also for a variable or memory that an initial block writes\n");
		log("after a delay (attribute sv_init_late).\n");
		log("\n");
		log("    -nets\n");
		log("        mark what initial blocks write with the value of a net at time 0, for\n");
		log("        -order. Run this before the processes are converted.\n");
		log("\n");
		log("    -order\n");
		log("        check only what initial blocks read at time 0: a value that depends\n");
		log("        on another initial block makes the module (* sv_degraded *). Run\n");
		log("        this before constant folding.\n");
		log("\n");
	}
	void execute(std::vector<std::string> args, RTLIL::Design *design) override
	{
		log_header(design, "Executing PROC_INITCHECK pass (check initial-block drivers).\n");
		bool order = args.size() > 1 && args[1] == "-order";
		bool nets = args.size() > 1 && args[1] == "-nets";
		extra_args(args, order || nets ? 2 : 1, design);
		if (nets) {
			for (auto mod : design->selected_modules())
				mark_net_reads(mod);
			return;
		}
		if (order) {
			for (auto mod : design->selected_modules())
				check_init_order(mod);
			return;
		}
		for (auto mod : design->selected_modules()) {
			auto degrade = [&](const char *name, const std::string &why, const std::string &src) {
				log_warning("[sv_degraded] Initial block drives `%s.%s' with %s; the model would drive it continuously.\n",
						log_id(mod), name, why.c_str());
				std::string cur = mod->get_string_attribute(ID(sv_degraded));
				std::string entry = stringf("initial-block value of %s (%s) @%s", name, why.c_str(), src.c_str());
				mod->set_string_attribute(ID(sv_degraded), cur.empty() ? entry : cur + "; " + entry);
			};
			const char *late_why = "a value written after a delay, which is dropped";
			std::vector<RTLIL::Wire*> marked;
			for (auto w : mod->wires()) {
				if (w->attributes.count(ID(sv_init_late))) {
					w->attributes.erase(ID(sv_init_late));
					w->attributes.erase(ID(sv_init_drv));
					degrade(log_id(w), late_why, w->get_src_attribute());
				}
				if (w->attributes.count(ID(sv_init_drv)))
					marked.push_back(w);
			}
			pool<std::string> late_mems;
			for (auto c : mod->cells())
				if (c->attributes.count(ID(sv_init_late))) {
					c->attributes.erase(ID(sv_init_late));
					std::string mem = RTLIL::unescape_id(c->getParam(ID::MEMID).decode_string());
					if (late_mems.insert(mem).second)
						degrade(mem.c_str(), late_why, c->get_src_attribute());
				}
			bool shared_mem = false;
			for (auto c : mod->cells())
				shared_mem = shared_mem || c->attributes.count(ID(sv_init_block));
			if (marked.empty() && !shared_mem)
				continue;

			ConstEval ce(mod);
			// Writes of several initial blocks to a memory (sv_init_block):
			// two may write a bit only with the same constant
			struct MemInit { int block; RTLIL::Const data, en; };
			dict<std::pair<std::string, int>, std::vector<MemInit>> init_words;
			for (auto c : mod->cells()) {
				if (!c->attributes.count(ID(sv_init_block)))
					continue;
				int block = c->attributes.at(ID(sv_init_block)).as_int();
				c->attributes.erase(ID(sv_init_block));
				std::string mem = RTLIL::unescape_id(c->getParam(ID::MEMID).decode_string());
				if (late_mems.count(mem))
					continue;
				RTLIL::SigSpec addr = c->getPort(ID::ADDR), en = c->getPort(ID::EN), data = c->getPort(ID::DATA), undef;
				bool race = !ce.eval(addr, undef) || !addr.is_fully_def() || !ce.eval(en, undef);
				bool known = ce.eval(data, undef);
				int width = c->getParam(ID::WIDTH).as_int(), words = c->getParam(ID::WORDS).as_int();
				for (int w = 0; w < words && !race; w++) {
					MemInit init = {block, known ? data.extract(w * width, width).as_const() : RTLIL::Const(), en.as_const()};
					auto &others = init_words[{mem, addr.as_int() + w}];
					for (auto &other : others)
						for (int i = 0; i < width && other.block != block; i++)
							if (init.en[i] != State::S0 && other.en[i] != State::S0 &&
									(!known || GetSize(other.data) == 0 || init.data[i] != other.data[i]))
								race = true;
					others.push_back(init);
				}
				if (race && late_mems.insert(mem).second)
					degrade(mem.c_str(), "a value that depends on the order of two initial blocks, which is not defined", c->get_src_attribute());
			}
			if (marked.empty())
				continue;
			dict<RTLIL::SigBit, std::vector<RTLIL::SigBit>> conn_drv;
			for (auto &conn : mod->connections())
				for (int i = 0; i < GetSize(conn.first); i++)
					if (conn.first[i].wire)
						conn_drv[conn.first[i]].push_back(conn.second[i]);
			dict<RTLIL::SigBit, RTLIL::Cell*> cell_drv;
			for (auto c : mod->cells())
				for (auto &p : c->connections())
					if (c->output(p.first))
						for (auto b : p.second)
							if (b.wire)
								cell_drv[b] = c;
			// CONST: constants only; FREE: a function of constants and
			// $anyconst/$allconst outputs through combinational cells (a
			// time-0 constant, e.g. $urandom_range in an initial block);
			// OTHER: anything else (an input, an undriven wire, a
			// register, $anyseq, several drivers)
			enum Kind { CONST = 0, FREE = 1, OTHER = 2 };
			// the memories something writes after time 0
			pool<std::string> written_mems;
			for (auto c : mod->cells())
				if (c->type.in(ID($memwr), ID($memwr_v2)))
					written_mems.insert(c->getParam(ID::MEMID).decode_string());
			for (auto &proc : mod->processes)
				for (auto sync : proc.second->syncs)
					for (auto &wr : sync->mem_write_actions)
						written_mems.insert(wr.memid.str());
			CellTypes ct;
			ct.setup_internals_eval();
			ct.setup_stdcells_eval();
			dict<RTLIL::SigBit, Kind> memo;
			std::function<Kind(RTLIL::SigBit, int)> follow = [&](RTLIL::SigBit b, int depth) -> Kind {
				if (!b.wire)
					return CONST;
				if (depth > 2000)
					return OTHER;
				auto mi = memo.find(b);
				if (mi != memo.end())
					return mi->second;
				memo[b] = OTHER;   // a loop is OTHER
				Kind k = OTHER;
				auto ci = cell_drv.find(b);
				auto it = conn_drv.find(b);
				if (ci != cell_drv.end()) {
					RTLIL::Cell *c = ci->second;
					if (c->type.in(ID($anyconst), ID($allconst)))
						k = FREE;
					else if (c->type.in(ID($memrd), ID($memrd_v2)) && it == conn_drv.end() &&
							c->get_bool_attribute(ID(sv_init_read)) && !c->getParam(ID::CLK_ENABLE).as_bool() &&
							!written_mems.count(c->getParam(ID::MEMID).decode_string())) {
						// a read in an initial block of a memory that
						// only $meminit cells of the same block write
						k = FREE;
						for (auto &p : c->connections())
							if (c->input(p.first) && p.first.in(ID::ADDR, ID::EN, ID::ARST, ID::SRST))
								for (auto ib : p.second)
									k = std::max(k, follow(ib, depth + 1));
					} else if (ct.cell_evaluable(c->type) && (it == conn_drv.end())) {
						k = CONST;
						for (auto &p : c->connections()) {
							if (!c->input(p.first))
								continue;
							for (auto ib : p.second)
								k = std::max(k, follow(ib, depth + 1));
							if (k == OTHER)
								break;
						}
					}
				} else if (it != conn_drv.end() && GetSize(it->second) == 1)
					k = follow(it->second[0], depth + 1);
				memo[b] = k;
				return k;
			};
			// an initial block that leaves a variable as it found it (a
			// branch not taken) is no source of its value: the driver is
			// the undriven wire that stands for the value before the block
			auto unchanged = [&](RTLIL::SigBit d, RTLIL::SigBit var) {
				for (int hops = 0; d.wire && hops < 100; hops++) {
					if (d.wire->attributes.count(ID(sv_init_race)))
						return d.offset == var.offset && !conn_drv.count(d) && !cell_drv.count(d) &&
								d.wire->get_string_attribute(ID(sv_init_race)) == var.wire->name.str();
					auto it = conn_drv.find(d);
					if (it == conn_drv.end() || GetSize(it->second) != 1 || cell_drv.count(d))
						return false;
					d = it->second[0];
				}
				return false;
			};
			for (auto w : marked) {
				std::string why;
				const RTLIL::Const &mask = w->attributes.at(ID(sv_init_drv));
				for (int k = 0; k < w->width && why.empty(); k++) {
					if (k < GetSize(mask) && mask[k] != RTLIL::State::S1)
						continue;
					RTLIL::SigBit b(w, k);
					std::vector<RTLIL::SigBit> drv;
					auto it = conn_drv.find(b);
					if (it != conn_drv.end())
						for (auto d : it->second)
							if (!unchanged(d, b))
								drv.push_back(d);
					if (cell_drv.count(b))
						drv.push_back(b);   // follow(b) reads the cell
					if (drv.empty())
						continue;
					if (GetSize(drv) > 1)
						memo.erase(b);
					int nconst = 0, nfree = 0;
					for (auto d : drv) {
						Kind kd = follow(d, 0);
						if (kd == CONST)
							nconst++;
						else if (kd == FREE)
							nfree++;
					}
					int n = GetSize(drv);
					if (n == 1 && nconst + nfree == 1)
						continue;
					if (n > 1 && nconst == n) {
						pool<RTLIL::SigBit> values;
						for (auto d : drv) {
							RTLIL::SigSpec value = d, undef;
							if (d != b && ce.eval(value, undef))
								values.insert(value[0]);
							else
								values.insert(d);
						}
						if (GetSize(values) == 1)
							continue;
						why = stringf("%d different time-0 values, from initial blocks whose order is not defined", n);
						continue;
					}
					why = n > 1 ? stringf("%d time-0 sources (a declaration initializer or initial blocks), not all constant", n)
							: std::string("a value that is not constant at time 0");
				}
				w->attributes.erase(ID(sv_init_drv));
				if (why.empty())
					continue;
				degrade(log_id(w), why, w->get_src_attribute());
			}
		}
	}
} ProcInitCheckPass;

PRIVATE_NAMESPACE_END
