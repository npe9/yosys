/*
 *  yosys -- Yosys Open SYnthesis Suite
 *
 *  Copyright (C) 2012  Claire Xenia Wolf <claire@yosyshq.com>
 *  Copyright (C) 2018  Ruben Undheim <ruben.undheim@gmail.com>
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

#include "kernel/yosys.h"
#include "kernel/celltypes.h"
#include "frontends/verific/verific.h"
#include <stdlib.h>
#include <stdio.h>
#include <set>

#ifndef _WIN32
#  include <unistd.h>
#endif


USING_YOSYS_NAMESPACE
PRIVATE_NAMESPACE_BEGIN

struct generate_port_decl_t {
	bool input, output;
	string portname;
	int index;
};

void generate(RTLIL::Design *design, const std::vector<std::string> &celltypes, const std::vector<generate_port_decl_t> &portdecls)
{
	std::set<RTLIL::IdString> found_celltypes;

	for (auto mod : design->modules())
	for (auto cell : mod->cells())
	{
		if (design->module(cell->type) != nullptr)
			continue;
		if (cell->type.begins_with("$") && !cell->type.begins_with("$__"))
			continue;
		for (auto &pattern : celltypes)
			if (patmatch(pattern.c_str(), cell->type.unescape().c_str()))
				found_celltypes.insert(cell->type);
	}

	for (auto &celltype : found_celltypes)
	{
		std::set<RTLIL::IdString> portnames;
		std::set<RTLIL::IdString> parameters;
		std::map<RTLIL::IdString, int> portwidths;
		log("Generate module for cell type %s:\n", celltype);

		for (auto mod : design->modules())
		for (auto cell : mod->cells())
			if (cell->type == celltype) {
				for (auto &conn : cell->connections()) {
					if (conn.first[0] != '$')
						portnames.insert(conn.first);
					portwidths[conn.first] = max(portwidths[conn.first], conn.second.size());
				}
				for (auto &para : cell->parameters)
					parameters.insert(para.first);
			}

		for (auto &decl : portdecls)
			if (decl.index > 0)
				portnames.insert(decl.portname);

		std::set<int> indices;
		for (int i = 0; i < int(portnames.size()); i++)
			indices.insert(i+1);

		std::vector<generate_port_decl_t> ports(portnames.size());

		for (auto &decl : portdecls)
			if (decl.index > 0) {
				portwidths[decl.portname] = max(portwidths[decl.portname], 1);
				portwidths[decl.portname] = max(portwidths[decl.portname], portwidths[stringf("$%d", decl.index)]);
				log("  port %d: %s [%d:0] %s\n", decl.index, decl.input ? decl.output ? "inout" : "input" : "output", portwidths[decl.portname]-1, RTLIL::unescape_id(decl.portname));
				if (indices.count(decl.index) > ports.size())
					log_error("Port index (%d) exceeds number of found ports (%d).\n", decl.index, int(ports.size()));
				if (indices.count(decl.index) == 0)
					log_error("Conflict on port index %d.\n", decl.index);
				indices.erase(decl.index);
				portnames.erase(decl.portname);
				ports[decl.index-1] = decl;
			}

		while (portnames.size() > 0) {
			RTLIL::IdString portname = *portnames.begin();
			for (auto &decl : portdecls)
				if (decl.index == 0 && patmatch(decl.portname.c_str(), portname.unescape().c_str())) {
					generate_port_decl_t d = decl;
					d.portname = portname.str();
					d.index = *indices.begin();
					log_assert(!indices.empty());
					indices.erase(d.index);
					ports[d.index-1] = d;
					portwidths[d.portname] = max(portwidths[d.portname], 1);
					log("  port %d: %s [%d:0] %s\n", d.index, d.input ? d.output ? "inout" : "input" : "output", portwidths[d.portname]-1, RTLIL::unescape_id(d.portname));
					goto found_matching_decl;
				}
			log_error("Can't match port %s.\n", portname.unescape());
		found_matching_decl:;
			portnames.erase(portname);
		}

		log_assert(indices.empty());

		RTLIL::Module *mod = new RTLIL::Module;
		mod->name = celltype;
		mod->attributes[ID::blackbox] = RTLIL::Const(1);
		design->add(mod);

		for (auto &decl : ports) {
			RTLIL::Wire *wire = mod->addWire(decl.portname, portwidths.at(decl.portname));
			wire->port_id = decl.index;
			wire->port_input = decl.input;
			wire->port_output = decl.output;
		}

		mod->fixup_ports();

		for (auto &para : parameters)
			log("  ignoring parameter %s.\n", para.unescape());

		log("  module %s created.\n", mod);
	}
}

// Return the "basic" type for an array item.
std::string basic_cell_type(const std::string celltype, int pos[3] = nullptr) {
	std::string basicType = celltype;
	if (celltype.compare(0, strlen("$array:"), "$array:") == 0) {
		int pos_idx = celltype.find_first_of(':');
		int pos_num = celltype.find_first_of(':', pos_idx + 1);
		int pos_type = celltype.find_first_of(':', pos_num + 1);
		basicType = celltype.substr(pos_type + 1);
		if (pos != nullptr) {
			pos[0] = pos_idx;
			pos[1] = pos_num;
			pos[2] = pos_type;
		}
	}
	return basicType;
}

// Try to read an IdString as a numbered connection name ("$123" or similar),
// writing the result to dst. If the string isn't of the right format, ignore
// dst and return false.
bool read_id_num(RTLIL::IdString str, int *dst)
{
	log_assert(dst);

	const char *c_str = str.c_str();
	if (c_str[0] != '$' || !('0' <= c_str[1] && c_str[1] <= '9'))
		return false;

	*dst = atoi(c_str + 1);
	return true;
}

// fe191: an interface port connected to a hierarchical name of an
// interface instance (`.m(core_i.i)', a bound checker's
// `.m_c_obi_data_if(core_i.m_c_obi_data_if)' in cv32e40s).  The frontend
// made the name an implicit one-bit wire, so the port was never expanded
// and every member the sub-module reads was a free wire.  The instance is
// looked up downward through instance names, else upward (IEEE 1800-2017
// 23.8): on every chain of instantiating modules, the nearest scope with
// an instance named like the first component.  1: found, the same
// interface module on every chain; 0: not; -1: a module on the way is
// still to be derived.
// whether any connection, cell port or process of `m' uses `wire'
// (`skip': a cell not counted)
static bool module_uses_wire(RTLIL::Module *m, RTLIL::Wire *wire, const RTLIL::Cell *skip = nullptr)
{
	bool used = false;
	auto check = [&](const RTLIL::SigSpec &sig) {
		for (auto &chunk : sig.chunks())
			if (chunk.wire == wire)
				used = true;
	};
	for (auto &conn : m->connections())
		check(conn.first), check(conn.second);
	for (auto cell : m->cells())
		if (cell != skip)
			for (auto &conn : cell->connections())
				check(conn.second);
	auto visit = [&](RTLIL::SigSpec &sig) { check(sig); };
	for (auto &it : m->processes)
		it.second->rewrite_sigspecs(visit);
	return used;
}

// drop the sv_degraded reasons of `m' that start with `prefix'
static void drop_degraded_prefix(RTLIL::Module &m, const std::string &prefix)
{
	std::string cur = m.get_string_attribute(ID(sv_degraded)), kept;
	if (cur.empty())
		return;
	for (size_t pos = 0; pos <= cur.size();) {
		size_t next = cur.find("; ", pos);
		std::string entry = cur.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
		if (!entry.empty() && entry.compare(0, prefix.size(), prefix) != 0)
			kept += (kept.empty() ? "" : "; ") + entry;
		if (next == std::string::npos)
			break;
		pos = next + 2;
	}
	if (kept.empty())
		m.attributes.erase(ID(sv_degraded));
	else
		m.set_string_attribute(ID(sv_degraded), kept);
}

static int walk_interface_down(RTLIL::Design *design, RTLIL::Module *mod, std::string rest, RTLIL::Module *&iface)
{
	auto underived = [&](RTLIL::Cell *c, RTLIL::Module *m) {
		if (!m)
			return design->module("$abstract" + c->type.str()) != nullptr;
		return !c->parameters.empty() && !c->type.begins_with("$paramod");
	};
	for (int depth = 0; depth < 64 && mod; depth++) {
		if (RTLIL::Cell *c = mod->cell(RTLIL::escape_id(rest))) {
			RTLIL::Module *im = design->module(c->type);
			if (underived(c, im))
				return -1;
			if (!im || !im->get_bool_attribute(ID::is_interface))
				return 0;
			iface = im;
			return 1;
		}
		// the longest instance-name prefix (generate scopes: `g[0].u_l')
		RTLIL::Cell *cell = nullptr;
		size_t cut = std::string::npos;
		for (size_t dot = rest.find('.'); dot != std::string::npos; dot = rest.find('.', dot + 1))
			if (RTLIL::Cell *c = mod->cell(RTLIL::escape_id(rest.substr(0, dot))))
				cell = c, cut = dot;
		if (!cell)
			return 0;
		RTLIL::Module *sub = design->module(cell->type);
		if (underived(cell, sub))
			return -1;
		if (!sub || sub->get_blackbox_attribute())
			return 0;
		rest = rest.substr(cut + 1);
		mod = sub;
	}
	return 0;
}

static std::string hier_module_base_name(RTLIL::Module *m)
{
	std::string h = m->get_string_attribute(ID::hdlname);
	if (!h.empty())
		return h;
	std::string n = m->name.str();
	if (!n.empty() && n[0] == '\\')
		return n.substr(1);
	size_t p = n.find('\\');
	if (p == std::string::npos)
		return n;
	std::string r = n.substr(p + 1);
	return r.substr(0, r.find_first_of("\\$"));
}

// a local scope named `head' in `m': an instance, or a generate scope
// (cells or wires named `head.<...>'; references, which are dotted
// names too, and ports do not count)
static bool hier_local_head(RTLIL::Module *m, const std::string &head)
{
	if (m->cell(RTLIL::escape_id(head)))
		return true;
	std::string prefix = "\\" + head + ".";
	for (auto c : m->cells())
		if (c->name.begins_with(prefix))
			return true;
	for (auto w : m->wires())
		if (w->name.begins_with(prefix) && !w->port_id && !w->get_bool_attribute(ID(sv_hierref)) &&
				!w->get_bool_attribute(ID::hierconn) && !w->has_attribute(ID(sv_upward_ref)) &&
				!w->get_bool_attribute(ID(sv_hierref_slice)))
			return true;
	return false;
}

static int resolve_interface_path(RTLIL::Design *design, RTLIL::Module *mod, const std::string &path,
		const pool<RTLIL::Module*> *used_modules, RTLIL::Module *&iface)
{
	iface = nullptr;
	size_t dot = path.find('.');
	if (dot == std::string::npos)
		return 0;
	std::string head = path.substr(0, dot);
	// downward first: a head that names a local scope is a downward name,
	// and a miss there is an error, not an upward search (23.8)
	if (hier_local_head(mod, head))
		return walk_interface_down(design, mod, path, iface);
	RTLIL::Module *found = nullptr;
	std::function<int(RTLIL::Module*, int)> up = [&](RTLIL::Module *m, int depth) -> int {
		if (depth > 32)
			return 0;
		// a scope whose module name is the head: by module name, not an instance further up
		if (hier_module_base_name(m) == head)
			return 0;
		std::vector<RTLIL::Module*> parents;
		pool<RTLIL::IdString> parent_names;
		for (auto pm : design->modules()) {
			if (pm->get_bool_attribute(ID::to_delete))
				continue;
			if (used_modules && !used_modules->count(pm))
				continue;
			for (auto c : pm->cells())
				if (c->type == m->name) {
					// a parent instantiating it with parameters not yet derived
					if (!c->parameters.empty() && !c->type.begins_with("$paramod"))
						return -1;
					if (parent_names.insert(pm->name).second)
						parents.push_back(pm);
				}
		}
		if (parents.empty())
			// a derived module is never a top: one no longer instantiated
			// waits for its parent's re-derivation
			return m->name.begins_with("$") && !m->get_bool_attribute(ID::top) && !m->get_bool_attribute(ID::initial_top) ? -1 : 0;
		for (auto pm : parents) {
			if (!hier_local_head(pm, head)) {
				int r = up(pm, depth + 1);
				if (r <= 0)
					return r;
				continue;
			}
			RTLIL::Module *im = nullptr;
			int r = walk_interface_down(design, pm, path, im);
			if (r <= 0)
				return r;
			if (found && found != im)
				return 0;
			found = im;
		}
		return 1;
	};
	int r = up(mod, 0);
	if (r > 0 && found) {
		iface = found;
		return 1;
	}
	return r < 0 ? -1 : 0;
}

// rounds a hierarchical interface connection has waited (bounded: a
// connection that never resolves is left implicit, i.e. degraded)
static dict<std::pair<RTLIL::IdString, RTLIL::IdString>, int> hier_interface_rounds;

// A helper struct for expanding a module's interface connections in expand_module
struct IFExpander
{
	IFExpander (RTLIL::Design &design, RTLIL::Module &m)
		: design(design), module(m), has_interfaces_not_found(false)
	{
		// Keep track of all derived interfaces available in the current
		// module in 'interfaces_in_module':
		for (auto cell : module.cells()) {
			if(!cell->get_bool_attribute(ID::is_interface))
				continue;

			interfaces_in_module[cell->name] = design.module(cell->type);
		}
	}

	RTLIL::Design                          &design;
	RTLIL::Module                          &module;
	dict<RTLIL::IdString, RTLIL::Module*>   interfaces_in_module;

	bool                                    has_interfaces_not_found;
	// fe145: an interface port connected by `.*' (the cell has no module_not_derived mark)
	bool                                    wildcard_interface = false;
	std::vector<RTLIL::IdString>            connections_to_remove;
	std::vector<std::pair<RTLIL::IdString, RTLIL::IdString>> positional_renames;
	std::vector<RTLIL::IdString>            connections_to_add_name;
	std::vector<RTLIL::SigSpec>             connections_to_add_signal;
	dict<RTLIL::IdString, RTLIL::Module*>   interfaces_to_add_to_submodule;
	dict<RTLIL::IdString, RTLIL::IdString>  modports_used_in_submodule;
	// members of an interface that the parent, itself holding a modport view,
	// does not have: (port member in the sub-module, name in the parent)
	std::vector<std::pair<RTLIL::IdString, RTLIL::IdString>> members_outside_view;
	// fe191: the modules in use (upward lookups count only their instances)
	const pool<RTLIL::Module*>             *used_modules = nullptr;
	// fe191: implicit wires of hierarchical interface connections resolved for this cell
	std::vector<RTLIL::Wire*>               hier_interface_wires;
	// fe191: (member port of the sub-module, the reference connected to it)
	std::vector<std::pair<RTLIL::IdString, RTLIL::Wire*>> hier_interface_refs;

	// Reset the per-cell state
	void start_cell()
	{
		hier_interface_wires.clear();
		hier_interface_refs.clear();
		has_interfaces_not_found = false;
		wildcard_interface = false;
		connections_to_remove.clear();
		positional_renames.clear();
		connections_to_add_name.clear();
		connections_to_add_signal.clear();
		interfaces_to_add_to_submodule.clear();
		modports_used_in_submodule.clear();
		members_outside_view.clear();
	}

	// Set has_interfaces_not_found if there are pending interfaces that
	// haven't been found yet (and might be found in the future). Print a
	// warning if we've already gone over all the cells in the module.
	void on_missing_interface(RTLIL::IdString interface_name)
	{
		// If there are cells that haven't yet been processed, maybe
		// we'll find this interface in the future.
		if (module.get_bool_attribute(ID::cells_not_processed)) {
			has_interfaces_not_found = true;
			return;
		}

		// Otherwise, we have already gone over all cells in this
		// module and the interface has still not been found. Warn
		// about it and don't set has_interfaces_not_found (to avoid a
		// loop).
		log_warning("Could not find interface instance for `%s' in `%s'\n",
			    interface_name.unescape(), &module);
	}

	// Handle an interface connection from the module
	void on_interface(RTLIL::Module        &submodule,
	                  RTLIL::IdString       conn_name,
	                  const RTLIL::SigSpec &conn_signals,
	                  RTLIL::IdString       port_name = {})
	{
		if (port_name.empty())
			port_name = conn_name;
		// Check if the connected wire is a potential interface in the parent module
		std::string interface_name_str = conn_signals[0].wire->name.str();
		// Strip the prefix '$dummywireforinterface' from the dummy wire to get the name
		interface_name_str.replace(0,23,"");
		interface_name_str = "\\" + interface_name_str;
		RTLIL::IdString interface_name = interface_name_str;

		// If 'interfaces' in the cell have not be been handled yet, we aren't
		// ready to derive the sub-module either
		if (!module.get_bool_attribute(ID::interfaces_replaced_in_module)) {
			on_missing_interface(interface_name);
			return;
		}

		// Check if the interface instance is present in module. Interface
		// instances may either have the plain name or the name appended with
		// '_inst_from_top_dummy'. Check for both of them here
		int nexactmatch = interfaces_in_module.count(interface_name) > 0;
		std::string interface_name_str2 =  interface_name_str + "_inst_from_top_dummy";
		RTLIL::IdString interface_name2 = interface_name_str2;
		int nmatch2 = interfaces_in_module.count(interface_name2) > 0;

		// If we can't find either name, this is a missing interface.
		if (! (nexactmatch || nmatch2)) {
			on_missing_interface(interface_name);
			return;
		}

		if (nexactmatch != 0) // Choose the one with the plain name if it exists
			interface_name2 = interface_name;

		RTLIL::Module *mod_replace_ports = interfaces_in_module.at(interface_name2);

		// Go over all wires in interface, and add replacements to lists.
		for (auto mod_wire : mod_replace_ports->wires()) {
			std::string signal_name1 = port_name.str() + "." + mod_wire->name.unescape();
			std::string signal_name2 = interface_name.str() + "." + mod_wire->name.unescape();
			RTLIL::Wire *wire_in_parent = module.wire(signal_name2);
			if (wire_in_parent == nullptr) {
				// The parent holds this interface through a modport, which
				// narrows it to that modport's members (IEEE 1800-2017 25.5).
				// A sub-module's own modport may still not need this one;
				// only its derived ports tell, so check_view_members() decides.
				if (!submodule.wire(port_name)->get_string_attribute(ID::interface_modport).empty()) {
					members_outside_view.push_back({RTLIL::IdString(signal_name1), RTLIL::IdString(signal_name2)});
					continue;
				}
				log_error("Could not find signal '%s' in '%s'\n",
					  signal_name2.c_str(), module.name.unescape());
			}
			connections_to_add_name.push_back(RTLIL::IdString(signal_name1));
			connections_to_add_signal.push_back(wire_in_parent);
		}
		connections_to_remove.push_back(conn_name);
		interfaces_to_add_to_submodule[port_name] = interfaces_in_module.at(interface_name2);

		// Find if the sub-module has set a modport for the current interface
		// connection. Add any modports to a dict which will be passed to
		// AstModule::derive
		string modport_name = submodule.wire(port_name)->get_string_attribute(ID::interface_modport);
		if (!modport_name.empty()) {
			modports_used_in_submodule[port_name] = "\\" + modport_name;
		}
	}

	// With the sub-module derived: a member its modport does use must exist in
	// the parent's view.
	void check_view_members(RTLIL::Cell &cell, const RTLIL::Module &derived)
	{
		for (auto &it : members_outside_view)
			if (derived.wire(it.first) != nullptr)
				log_error("Could not find signal '%s' in '%s'\n",
					  it.second.c_str(), module.name.unescape());
		// The members its modport leaves out are not ports of the derived module
		for (auto &name : connections_to_add_name)
			if (derived.wire(name) == nullptr)
				cell.unsetPort(name);
	}

	// fe191: an interface port connected to the implicit wire of a
	// hierarchical name (see resolve_interface_path).  Each member
	// `port.m' is connected to a reference `path.m' here, declared at the
	// member's width and marked like a downward reference (sv_hierref,
	// hierconn): flatten joins it to the instance's member by name, and
	// forwards it upward (fe190) when the instance is further up.  Left
	// unresolved, the connection stays the implicit, degraded wire.
	void on_hier_interface(RTLIL::Module &submodule, RTLIL::IdString port_name, RTLIL::Wire *wire)
	{
		std::string path = wire->name.str().substr(1);
		RTLIL::Module *iface = nullptr;
		int r = resolve_interface_path(&design, &module, path, used_modules, iface);
		if (r < 0) {
			if (++hier_interface_rounds[{module.name, wire->name}] <= 16) {
				has_interfaces_not_found = true;
				return;
			}
			r = 0;
		}
		if (r == 0)
			return;
		std::vector<std::pair<RTLIL::IdString, RTLIL::Wire*>> members;
		for (auto mod_wire : iface->wires()) {
			if (!mod_wire->name.isPublic())
				continue;
			RTLIL::IdString ref_name = "\\" + path + "." + mod_wire->name.unescape();
			RTLIL::Wire *ref = module.wire(ref_name);
			// a wire of that name that is not a reference of the same width: leave it all implicit
			if (ref && (ref->width != mod_wire->width || !ref->get_bool_attribute(ID(sv_hierref)) || ref->port_id))
				return;
			members.push_back({mod_wire->name, ref});
		}
		for (auto &m : members) {
			RTLIL::Wire *ref = m.second;
			if (!ref) {
				RTLIL::Wire *mod_wire = iface->wire(m.first);
				ref = module.addWire("\\" + path + "." + m.first.unescape(), mod_wire->width);
				ref->is_signed = mod_wire->is_signed;
				ref->set_bool_attribute(ID(sv_hierref));
				ref->set_bool_attribute(ID::hierconn);
				if (wire->has_attribute(ID::src))
					ref->attributes[ID::src] = wire->attributes.at(ID::src);
			}
			connections_to_add_name.push_back(RTLIL::IdString(port_name.str() + "." + m.first.unescape()));
			connections_to_add_signal.push_back(ref);
			hier_interface_refs.push_back({connections_to_add_name.back(), ref});
		}
		log("Connecting interface port %s.%s to the interface instance %s (hierarchical name).\n",
				log_id(module.name), log_id(port_name), path.c_str());
		connections_to_remove.push_back(port_name);
		interfaces_to_add_to_submodule[port_name] = iface;
		string modport_name = submodule.wire(port_name)->get_string_attribute(ID::interface_modport);
		if (!modport_name.empty())
			modports_used_in_submodule[port_name] = "\\" + modport_name;
		hier_interface_wires.push_back(wire);
	}

	// fe191: once the cell no longer connects it, a resolved hierarchical
	// interface name's implicit wire and its degradation go, unless
	// something else in the module still reads or drives it
	void drop_hier_interface_wires()
	{
		for (auto wire : hier_interface_wires) {
			if (module.wire(wire->name) != wire)
				continue;
			if (module_uses_wire(&module, wire))
				continue;
			drop_degraded_prefix(module, "Identifier `" + wire->name.str() + "' is implicitly declared. @");
			module.remove(pool<RTLIL::Wire*>{wire});
		}
	}

	// fe191: with the sub-module derived, each member reference it still
	// connects is pending until flatten joins it (the reason flatten drops
	// on the join, as for fe190's references): a flow that does not flatten
	// keeps the free wires degraded
	// A member the derived sub-module does not use is not connected: its
	// reference would never be read, so flatten would never join it.  A
	// sub-module that passes the interface on (to an instance's interface
	// port, or by `.*') uses its members only once that instance is
	// expanded: then every member stays connected.
	void mark_hier_interface_refs(RTLIL::Cell &cell, RTLIL::Module &derived)
	{
		pool<RTLIL::IdString> passed_on;
		for (auto c : derived.cells()) {
			if (c->get_bool_attribute(ID::wildcard_port_conns))
				for (auto &it : hier_interface_refs)
					passed_on.insert(it.first);
			for (auto &conn : c->connections())
				for (auto &chunk : conn.second.chunks())
					if (chunk.wire && chunk.wire->name.begins_with("$dummywireforinterface"))
						passed_on.insert(RTLIL::IdString("\\" + chunk.wire->name.str().substr(23)));
		}
		for (auto &it : hier_interface_refs) {
			if (module.wire(it.second->name) != it.second)
				continue;
			RTLIL::Wire *mw = derived.wire(it.first);
			std::string member = it.first.str();
			bool via_port = passed_on.count(it.first) || passed_on.count(RTLIL::IdString(member.substr(0, member.find('.'))));
			if (!cell.hasPort(it.first) || !mw || (!via_port && !module_uses_wire(&derived, mw))) {
				cell.unsetPort(it.first);
				// (the frontend may have declared it at its width already, fe190, pending)
				if (!module_uses_wire(&module, it.second)) {
					drop_degraded_prefix(module, stringf("Hierarchical reference `%s' is not joined yet. @", it.second->name.c_str()));
					module.remove(pool<RTLIL::Wire*>{it.second});
				}
				continue;
			}
			std::string entry = stringf("Hierarchical reference `%s' is not joined yet. @module %s", it.second->name.c_str(), log_id(module.name));
			std::string cur = module.get_string_attribute(ID(sv_degraded));
			if (("; " + cur + "; ").find("; " + entry + "; ") != std::string::npos)
				continue;
			module.set_string_attribute(ID(sv_degraded), cur.empty() ? entry : cur + "; " + entry);
		}
	}

	// Handle a single connection from the module, making a note to expand
	// it if it's an interface connection.
	void on_connection(RTLIL::Module        &submodule,
	                   RTLIL::IdString       conn_name,
	                   const RTLIL::SigSpec &conn_signals)
	{
		// fe191: a named interface port connected to a hierarchical name
		if (!conn_signals.empty() && conn_signals.is_wire() && conn_name.isPublic()) {
			RTLIL::Wire *cw = conn_signals.as_wire();
			const RTLIL::Wire *pw = submodule.wire(conn_name);
			if (pw && pw->port_id && pw->get_bool_attribute(ID::is_interface) && cw->width == 1 &&
					cw->name.isPublic() && cw->get_bool_attribute(ID(sv_hierref)) && !cw->port_id &&
					cw->name.str().find('.') != std::string::npos) {
				on_hier_interface(submodule, conn_name, cw);
				return;
			}
		}
		int id = 0;
		bool positional = read_id_num(conn_name, &id);
		bool looks_like_iface =
			conn_signals.size() == 1 &&
			conn_signals[0].wire != nullptr &&
			conn_signals[0].wire->get_bool_attribute(ID::is_interface) &&
			conn_signals[0].wire->name.str().find("$dummywireforinterface") == 0;
		if (positional && !looks_like_iface) {
			bool sub_has_iface = false;
			for (auto wire : submodule.wires())
				if (wire->port_id && wire->get_bool_attribute(ID::is_interface))
					sub_has_iface = true;
			if (sub_has_iface) {
				for (auto wire : submodule.wires()) {
					if (wire->port_id == id && !wire->get_bool_attribute(ID::is_interface)) {
						positional_renames.push_back({conn_name, wire->name});
						return;
					}
				}
			}
		}

		// Does the connection look like an interface
		if (!looks_like_iface)
			return;

		// Check if the connection is present as an interface in the sub-module's port list
		if (positional) {
			// IEEE 1800-2009 23.3.2: a positional port is the port at that index.
			// Resolve it before expansion so the interface is connected by name.
			RTLIL::IdString iface_port;
			for (auto wire : submodule.wires()) {
				if (wire->port_id == id && wire->get_bool_attribute(ID::is_interface)) {
					iface_port = wire->name;
					break;
				}
			}
			if (iface_port.empty()) {
				for (auto wire : submodule.wires()) {
					if (wire->port_id == id) {
						positional_renames.push_back({conn_name, wire->name});
						return;
					}
				}
				log_error("Unable to connect `%s' to submodule `%s' with positional interface argument `%s'!\n",
					module.name,
					submodule.name,
					conn_signals[0].wire->name.str().substr(23)
				);
			}
			on_interface(submodule, conn_name, conn_signals, iface_port);
			return;
		} else {
			// Lookup connection by name
			const RTLIL::Wire *wire = submodule.wire(conn_name);
			if (!wire || !wire->get_bool_attribute(ID::is_interface))
				return;
			}
		// If the connection looks like an interface, handle it.
		on_interface(submodule, conn_name, conn_signals);
	}

	// Iterate over the connections in a cell, tracking any interface
	// connections
	void visit_connections(const RTLIL::Cell &cell,
			       RTLIL::Module     &submodule)
	{
		for (const auto &conn : cell.connections()) {
			on_connection(submodule, conn.first, conn.second);
		}
		// fe145: `.*` connects an interface port to the parent's interface
		// of the same name (IEEE 1800-2017 23.3.2.4).  The wildcard is only
		// expanded after the hierarchy loop, too late to derive the
		// sub-module with that interface, so it is taken as `.p(p)' here.
		if (!cell.get_bool_attribute(ID::wildcard_port_conns))
			return;
		for (auto wire : submodule.wires()) {
			if (!wire->port_id || !wire->get_bool_attribute(ID::is_interface) || cell.connections().count(wire->name))
				continue;
			// named as genrtlil names it (on_interface strips the 23-character prefix `$dummywireforinterface\\`)
			RTLIL::IdString dummy_name = "$dummywireforinterface" + wire->name.str();
			RTLIL::Wire *parent_port = module.wire(wire->name);
			bool parent_has = interfaces_in_module.count(wire->name) ||
					interfaces_in_module.count(wire->name.str() + "_inst_from_top_dummy") ||
					(parent_port && parent_port->port_id && parent_port->get_bool_attribute(ID::is_interface));
			if (!parent_has)
				continue;
			RTLIL::Wire *dummy = module.wire(dummy_name);
			if (!dummy) {
				dummy = module.addWire(dummy_name);
				dummy->set_bool_attribute(ID::is_interface);
			}
			on_connection(submodule, wire->name, RTLIL::SigSpec(dummy));
			wildcard_interface = true;
		}
	}

	// Add/remove connections to the cell as necessary, replacing any SV
	// interface port connection with the individual signal connections.
	void rewrite_interface_connections(RTLIL::Cell &cell) const
	{
		for(unsigned int i=0;i<connections_to_add_name.size();i++) {
			cell.connections_[connections_to_add_name[i]] = connections_to_add_signal[i];
		}
		// Remove the connection for the interface itself:
		for(unsigned int i=0;i<connections_to_remove.size();i++) {
			cell.connections_.erase(connections_to_remove[i]);
		}
		// Other positional ports keep their names when the interface port expands.
		for (auto &ren : positional_renames) {
			auto it = cell.connections_.find(ren.first);
			if (it == cell.connections_.end())
				continue;
			cell.connections_[ren.second] = it->second;
			cell.connections_.erase(it);
		}
	}
};

// Get a module needed by a cell, either by deriving an abstract module or by
// loading one from a directory in libdirs.
//
// If the module can't be found and check is true then exit with an error
// message. Otherwise, return a pointer to the module if we derived or loaded
// something. or null otherwise (the module should be blackbox or we couldn't
// find it and check is not set).
// `hierarchy -check -permissive`: a missing module becomes a blackbox with
// a warning (the fork's historical leniency) instead of an error; the
// parent module is marked (* sv_degraded *) either way it survives.
static bool hierarchy_permissive = false;

RTLIL::Module *get_module(RTLIL::Design                  &design,
                          RTLIL::Cell                    &cell,
                          RTLIL::Module                  &parent,
                          bool                            check,
                          const std::vector<std::string> &libdirs)
{
	std::string cell_type = cell.type.str();
	RTLIL::Module *abs_mod = design.module("$abstract" + cell_type);
	if (abs_mod) {
		cell.type = abs_mod->derive(&design, cell.parameters);
		cell.parameters.clear();
		RTLIL::Module *mod = design.module(cell.type);
		log_assert(mod);
		return mod;
	}

	// Internal cell types have no module to load. With check set they
	// must at least be known cell types.  Frontend-emitted escaped forms
	// ("\$sva" property-tree cells) are pseudo-internal too: they are
	// validated by sva2check, not by module port checking.
	if (cell_type[0] == '$' || (cell_type.size() > 1 && cell_type[0] == '\\' && cell_type[1] == '$')) {
		if (cell_type[0] == '$' && check && !yosys_celltypes.cell_known(cell.type))
			log_error("Cell type `%s' referenced in module `%s' in cell `%s' is neither a known internal cell type nor part of the design.\n",
			          cell_type.c_str(), parent.name.c_str(), cell.name.c_str());
		return nullptr;
	}

	for (auto &dir : libdirs) {
		static const vector<pair<string, string>> extensions_list =
			{
			 {".v", "verilog"},
			 {".sv", "verilog -sv"},
			 {".il", "rtlil"}
			};

		for (auto &ext : extensions_list) {
			std::string filename = dir + "/" + cell.type.unescape() + ext.first;
			if (!check_file_exists(filename))
				continue;

			Frontend::frontend_call(&design, NULL, filename, ext.second);
			RTLIL::Module *mod = design.module(cell.type);
			if (!mod)
				log_error("File `%s' from libdir does not declare module `%s'.\n",
				          filename.c_str(), cell_type.c_str());
			return mod;
		}
	}

	// We couldn't find the module anywhere. A single translation unit often
	// instantiates primitives that live in another file. Keep the parent so
	// its own logic still synthesizes.
	if (check && !hierarchy_permissive)
		log_error("Module `%s' referenced in module `%s' in cell `%s' is not part of the design.  [`hierarchy -check -permissive` keeps it as a black box and marks the parent (* sv_degraded *)]\n",
		          cell_type.c_str(), parent.name.c_str(), cell.name.c_str());
	if (check) {
		log_warning("Module `%s' referenced in module `%s' is not part of the design; treating it as a black box.\n",
		            cell_type.c_str(), parent.name.c_str());
		IdString attr = IdString("\\sv_degraded");
		std::string cur;
		if (parent.attributes.count(attr))
			cur = parent.attributes.at(attr).decode_string();
		std::string entry = stringf("missing module %s (blackbox) @cell %s", cell_type.c_str(), log_id(cell.name));
		parent.attributes[attr] = RTLIL::Const(cur.empty() ? entry : cur + "; " + entry);
	}

	RTLIL::Module *bb = design.addModule(cell.type);
	bb->set_bool_attribute(ID::blackbox);
	bb->set_bool_attribute(IdString("\\sv_missing_blackbox"));
	int array_num = 1;
	if (cell.attributes.count(IdString("\\sv_array_count")))
		array_num = cell.attributes.at(IdString("\\sv_array_count")).as_int();
	if (array_num < 1)
		array_num = 1;
	int port_id = 1;
	for (auto &conn : cell.connections()) {
		if (bb->wire(conn.first))
			continue;
		int width = GetSize(conn.second);
		if (array_num > 1 && width % array_num == 0)
			width /= array_num;
		if (width < 1)
			width = 1;
		RTLIL::Wire *wire = bb->addWire(conn.first, width);
		wire->port_id = port_id++;
		wire->port_input = true;
		wire->port_output = true;
	}
	bb->fixup_ports();
	return bb;
}

// Check that the connections on the cell match those that are defined
// on the type: each named connection should match the name of a port
// and each positional connection should have an index smaller than
// the number of ports.
//
// Also do the same checks on the specified parameters.
void check_cell_connections(const RTLIL::Module &module, RTLIL::Cell &cell, RTLIL::Module &mod)
{
	int id;
	for (auto &conn : cell.connections()) {
		if (read_id_num(conn.first, &id)) {
			if (id <= 0 || id > GetSize(mod.ports))
				log_error("Module `%s' referenced in module `%s' in cell `%s' "
				          "has only %d ports, requested port %d.\n",
				          cell.type.unescape(), &module, &cell,
				          GetSize(mod.ports), id);
			continue;
		}

		const RTLIL::Wire* wire = mod.wire(conn.first);
		if (!wire || wire->port_id == 0) {
			log_error("Module `%s' referenced in module `%s' in cell `%s' "
			          "does not have a port named '%s'.\n",
			          cell.type.unescape(), &module, &cell,
			          conn.first.unescape());
		}
	}
	if (mod.get_bool_attribute(IdString("\\sv_missing_blackbox")))
		return;
	for (auto &param : cell.parameters) {
		if (read_id_num(param.first, &id)) {
			if (id <= 0 || id > GetSize(mod.avail_parameters))
				log_error("Module `%s' referenced in module `%s' in cell `%s' "
				          "has only %d parameters, requested parameter %d.\n",
				          cell.type.unescape(), &module, &cell,
				          GetSize(mod.avail_parameters), id);
			continue;
		}

		if (mod.avail_parameters.count(param.first) == 0 &&
		    param.first[0] != '$' &&
		    strchr(param.first.c_str(), '.') == NULL) {
			log_error("Module `%s' referenced in module `%s' in cell `%s' "
			          "does not have a parameter named '%s'.\n",
			          cell.type.unescape(), &module, &cell,
			          param.first.unescape());
		}
	}
}

// fe199: whether a module still has local interface instances it has not
// expanded (`ifc mi()': read with -defer, waiting for `$abstract\ifc'; or a
// template that is never expanded itself).  A module derived for its
// interface ports is cloned from this module's AST, so deriving it before
// then leaves those instances' members implicit nets (`mi.s_req.req');
// cv32e40x_core under cv32e40x_wrapper's interface ports.
static bool local_interfaces_pending(RTLIL::Design *design, RTLIL::Module *mod)
{
	if (mod->get_bool_attribute(ID::interfaces_replaced_in_module))
		return false;
	for (auto c : mod->cells()) {
		RTLIL::Module *m = design->module(c->type);
		if (m == nullptr && c->type.begins_with("\\"))
			m = design->module("$abstract" + c->type.str());
		if (m != nullptr && m->get_bool_attribute(ID::is_interface))
			return true;
	}
	return false;
}

bool expand_module(RTLIL::Design *design, RTLIL::Module *module, bool flag_check, bool flag_simcheck, bool flag_smtcheck,
		   std::vector<std::string> &libdirs, const pool<RTLIL::Module*> *used_modules = nullptr)
{
	bool did_something = false;
	std::map<RTLIL::Cell*, std::pair<int, int>> array_cells;
	std::string filename;

	bool has_interface_ports = false;

	// If any of the ports are actually interface ports, we will always need to
	// reprocess the module:
	if(!module->get_bool_attribute(ID::interfaces_replaced_in_module)) {
		for (auto wire : module->wires()) {
			if ((wire->port_input || wire->port_output) && wire->get_bool_attribute(ID::is_interface))
				has_interface_ports = true;
		}
	}

	// fe159: the interface type of an interface port that nothing connects
	// (a top module's: a standalone checker `module chk(my_intf.mp a)') is
	// what gives `a.<member>' its declaration.  Without the interface the
	// members silently became implicit 1-bit nets; under -check name the
	// missing interface like a missing module.
	if (has_interface_ports && flag_check) {
		for (auto wire : module->wires()) {
			if (!(wire->port_input || wire->port_output) || !wire->get_bool_attribute(ID::is_interface))
				continue;
			std::string itype = wire->get_string_attribute(ID::interface_type);
			if (itype.empty() || design->module(RTLIL::escape_id(itype)) != nullptr)
				continue;
			// fe173: read with -defer, the interface is still `$abstract'
			// (expand_interfaces derives it with its default parameters)
			if (design->module("$abstract" + RTLIL::escape_id(itype)) != nullptr)
				continue;
			if (!hierarchy_permissive)
				log_error("Interface `%s' of interface port `%s' in module `%s' is not part of the design.\n",
						RTLIL::unescape_id(itype), log_id(wire->name), log_id(module->name));
			log_warning("Interface `%s' of interface port `%s' in module `%s' is not part of the design; its members are implicit nets.\n",
					RTLIL::unescape_id(itype), log_id(wire->name), log_id(module->name));
		}
	}

	IFExpander if_expander(*design, *module);
	if_expander.used_modules = used_modules;
	bool intf_pending = false;

	for (auto cell : module->cells())
	{
		if_expander.start_cell();

		if (cell->type.begins_with("$array:")) {
			int pos[3];
			basic_cell_type(cell->type.str(), pos);
			int pos_idx = pos[0];
			int pos_num = pos[1];
			int pos_type = pos[2];
			int idx = atoi(cell->type.substr(pos_idx + 1, pos_num).c_str());
			int num = atoi(cell->type.substr(pos_num + 1, pos_type).c_str());
			array_cells[cell] = std::pair<int, int>(idx, num);
			cell->attributes[IdString("\\sv_array_count")] = RTLIL::Const(num);
			cell->type = cell->type.substr(pos_type + 1);
		}

		RTLIL::Module *mod = design->module(cell->type);
		if (!mod)
		{
			mod = get_module(*design, *cell, *module, flag_check || flag_simcheck || flag_smtcheck, libdirs);

			// If we still don't have a module, treat the cell as a black box and skip
			// it. Otherwise, we either loaded or derived something so should set the
			// did_something flag before returning (to ensure we come back and expand
			// the thing we just loaded).
			if (mod)
				did_something = true;
			// fe197: an interface instance whose module only now became
			// available (read with -defer, `if_c_obi #(...)' was still
			// `$abstract'): the module's interfaces are expanded once, so
			// not before this one is collected too
			if (mod && mod->get_bool_attribute(ID::is_interface))
				intf_pending = true;

			continue;
		}

		log_assert(mod);

		// Go over all connections and check if any of them are SV
		// interfaces.
		if_expander.visit_connections(*cell, *mod);

		if (flag_check || flag_simcheck || flag_smtcheck)
			check_cell_connections(*module, *cell, *mod);

		if (mod->get_blackbox_attribute()) {
			if (flag_simcheck || (flag_smtcheck && !mod->get_bool_attribute(ID::smtlib2_module)))
				log_error("Module `%s' referenced in module `%s' in cell `%s' is a blackbox/whitebox module.\n",
						cell->type.c_str(), module->name.c_str(), cell->name.c_str());
			continue;
		}

		// If interface instances not yet found, skip cell for now, and say we did something, so that we will return back here:
		if(if_expander.has_interfaces_not_found) {
			did_something = true; // waiting for interfaces to be handled
			continue;
		}

		// fe199: the module this cell's interface variant is cloned from
		// expands its own interface instances first: without parameter
		// overrides that is the cell's module (wait for it), with them the
		// derived module, which the cell uses until then
		if (if_expander.interfaces_to_add_to_submodule.size() > 0 && local_interfaces_pending(design, mod)) {
			if (cell->parameters.size() > 0) {
				cell->type = mod->derive(design, cell->parameters);
				cell->parameters.clear();
			}
			did_something = true;
			continue;
		}

		if_expander.rewrite_interface_connections(*cell);
		if_expander.drop_hier_interface_wires();

		// If there are no overridden parameters AND not interfaces, then we can use the existing module instance as the type
		// for the cell:
		if (cell->parameters.size() == 0 &&
		    (if_expander.interfaces_to_add_to_submodule.size() == 0 ||
		     !(cell->get_bool_attribute(ID::module_not_derived) || if_expander.wildcard_interface))) {
			// If the cell being processed is an the interface instance itself, go down to "handle_interface_instance:",
			// so that the signals of the interface are added to the parent module.
			if (mod->get_bool_attribute(ID::is_interface)) {
				goto handle_interface_instance;
			}
			continue;
		}

		cell->type = mod->derive(design,
					 cell->parameters,
					 if_expander.interfaces_to_add_to_submodule,
					 if_expander.modports_used_in_submodule);
		if_expander.check_view_members(*cell, *design->module(cell->type));
		if_expander.mark_hier_interface_refs(*cell, *design->module(cell->type));
		cell->parameters.clear();
		did_something = true;

		handle_interface_instance:

			// We add all the signals of the interface explicitly to the parent module. This is always needed when we encounter
			// an interface instance:
			if (mod->get_bool_attribute(ID::is_interface) && cell->get_bool_attribute(ID::module_not_derived)) {
				cell->set_bool_attribute(ID::is_interface);
				RTLIL::Module *derived_module = design->module(cell->type);
				if_expander.interfaces_in_module[cell->name] = derived_module;
				did_something = true;
			}
		// We clear 'module_not_derived' such that we will not rederive the cell again (needed when there are interfaces connected to the cell)
		cell->attributes.erase(ID::module_not_derived);
	}
	// Clear the attribute 'cells_not_processed' such that it can be known that we
	// have been through all cells at least once, and that we can know whether
	// to flag an error because of interface instances not found:
	module->attributes.erase(ID::cells_not_processed);


	// fe197: an interface instance still pending: the instances collected
	// this round are collected again in the next one (expand_interfaces
	// replaces the module once; cv32e40s_core with `xif' found and its two
	// `if_c_obi #(...)' not yet derived was expanded with `xif' only, and
	// the OBI members never became wires)
	if (intf_pending && !module->get_bool_attribute(ID::interfaces_replaced_in_module)) {
		for (auto &it : if_expander.interfaces_in_module)
			if (RTLIL::Cell *c = module->cell(it.first))
				c->set_bool_attribute(ID::module_not_derived);
		return true;
	}

	// If any interface instances or interface ports were found in the module, we need to rederive it completely:
	if ((if_expander.interfaces_in_module.size() > 0 || has_interface_ports) && !module->get_bool_attribute(ID::interfaces_replaced_in_module)) {
		module->expand_interfaces(design, if_expander.interfaces_in_module);
		return did_something;
	}

	// Now that modules have been derived, we may want to reprocess this
	// module given the additional available context.
	if (module->reprocess_if_necessary(design))
		return true;

	// with its instances derived (a round in which nothing changed here),
	// a module's wider downward hierarchical references can be declared at
	// their targets' widths, and its upward references (a bound checker's
	// `target.sig`) turned into input ports (AstModule)
	if (!did_something && module->resolve_hierrefs(design, used_modules))
		return true;

	for (auto &it : array_cells)
	{
		RTLIL::Cell *cell = it.first;
		int idx = it.second.first, num = it.second.second;

		if (design->module(cell->type) == nullptr)
			log_error("Array cell `%s.%s' of unknown type `%s'.\n", module, cell, cell->type.unescape());

		RTLIL::Module *mod = design->module(cell->type);

		for (auto &conn : cell->connections_) {
			int conn_size = conn.second.size();
			RTLIL::IdString portname = conn.first;
			if (portname.begins_with("$")) {
				int port_id = atoi(portname.substr(1).c_str());
				for (auto wire : mod->wires())
					if (wire->port_id == port_id) {
						portname = wire->name;
						break;
					}
			}
			if (mod->wire(portname) == nullptr)
				log_error("Array cell `%s.%s' connects to unknown port `%s'.\n", module, cell, conn.first.unescape());
			int port_size = mod->wire(portname)->width;
			if (conn_size == port_size || conn_size == 0)
				continue;
			if (conn_size != port_size*num)
				log_error("Array cell `%s.%s' has invalid port vs. signal size for port `%s'.\n", module, cell, conn.first.unescape());
			conn.second = conn.second.extract(port_size*idx, port_size);
		}
	}

	return did_something;
}

void hierarchy_worker(RTLIL::Design *design, std::set<RTLIL::Module*, IdString::compare_ptr_by_name<Module>> &used, RTLIL::Module *mod, int indent)
{
	if (used.count(mod) > 0)
		return;

	if (indent == 0)
		log("Top module:  %s\n", mod->name);
	else if (!mod->get_blackbox_attribute())
		log("Used module: %*s%s\n", indent, "", mod->name);
	used.insert(mod);

	for (auto cell : mod->cells()) {
		std::string celltype = cell->type.str();
		if (celltype.compare(0, strlen("$array:"), "$array:") == 0)
			celltype = basic_cell_type(celltype);
		if (design->module(celltype))
			hierarchy_worker(design, used, design->module(celltype), indent+4);
	}
}

// The modules elaborated as they stand: a cell with parameter overrides is about
// to be replaced by a derived module, so the module it names is only a template,
// with its parameters' defaults. Those need not be legal (`parameter N = -1`
// that every instance overrides, IEEE 1800-2017 23.10), and its contents are not
// part of the design.
static void elaborated_modules(RTLIL::Design *design, pool<RTLIL::Module*> &seen, RTLIL::Module *mod)
{
	if (!seen.insert(mod).second)
		return;
	for (auto cell : mod->cells()) {
		std::string celltype = cell->type.str();
		if (celltype.compare(0, strlen("$array:"), "$array:") == 0)
			celltype = basic_cell_type(celltype);
		RTLIL::Module *sub = design->module(celltype);
		if (sub && (cell->parameters.empty() || sub->get_blackbox_attribute()))
			elaborated_modules(design, seen, sub);
	}
}

// fe185: `bind M : p1, p2 ...' (IEEE 1800-2017 23.11) binds only the listed
// instances of M; the frontend places the bound instance in M itself (every
// instance), tagged with the list.  fe186: per derived module, exact when
// the listed instances are all of its instances under the top, dropped when
// none are, and otherwise one copy of the module per set of bound instances
// when every instantiating parent is a module of one instance; else the
// checker also observes (or a bound assumption constrains) an unlisted
// instance: M is degraded.
static std::string source_module_name(RTLIL::IdString name)
{
	std::string s = name.str();
	if (s.compare(0, 9, "$paramod\\") == 0 || s.compare(0, 9, "$paramod$") == 0) {
		size_t i = s.find('\\');
		if (i == std::string::npos)
			return s;
		std::string rest = s.substr(i + 1);
		return "\\" + rest.substr(0, rest.find('\\'));
	}
	return s;
}

// fe187: a bind written under a generate if/case of a scope module S is
// tagged sv_bind_guard=K (ast.cc apply_binds); S's derived modules where
// the branch is taken have a marker wire sv_bind_live=K.  The bound
// instance is kept when every instance of S under the top takes the
// branch, removed when none does; otherwise (or S not under the top) the
// condition is not applied: an error, a degradation with -permissive.
static void check_guarded_binds(RTLIL::Design *design, RTLIL::Module *top, bool permissive)
{
	dict<std::string, std::vector<RTLIL::Module*>> scope_mods; // source name -> module of each instance path
	dict<RTLIL::IdString, pool<std::string>> live;
	std::vector<std::pair<RTLIL::Module*, std::string>> work = {{top, std::string()}};
	pool<std::string> seen;
	scope_mods[source_module_name(top->name)].push_back(top);
	while (!work.empty()) {
		auto [mod, path] = work.back();
		work.pop_back();
		if (GetSize(path) > 4096 || !seen.insert(mod->name.str() + "@" + path).second)
			continue;
		for (auto cell : mod->cells()) {
			RTLIL::Module *sub = design->module(cell->type);
			if (!sub)
				continue;
			std::string p = (path.empty() ? "" : path + ".") + RTLIL::unescape_id(cell->name);
			scope_mods[source_module_name(sub->name)].push_back(sub);
			work.push_back({sub, p});
		}
	}
	for (auto mod : design->modules()) {
		std::vector<RTLIL::Wire*> markers;
		for (auto w : mod->wires())
			if (w->has_attribute(ID(sv_bind_live))) {
				live[mod->name].insert(w->get_string_attribute(ID(sv_bind_live)));
				markers.push_back(w);
			}
		if (!markers.empty())
			mod->remove(pool<RTLIL::Wire*>(markers.begin(), markers.end()));
	}
	for (auto mod : design->modules()) {
		std::vector<RTLIL::Cell*> drop;
		for (auto cell : mod->cells()) {
			if (!cell->has_attribute(ID(sv_bind_guard)))
				continue;
			std::string k = cell->get_string_attribute(ID(sv_bind_guard));
			std::string scope = cell->get_string_attribute(ID(sv_bind_guard_scope));
			cell->attributes.erase(ID(sv_bind_guard));
			cell->attributes.erase(ID(sv_bind_guard_scope));
			int taken = 0, not_taken = 0;
			if (scope_mods.count(scope))
				for (auto sm : scope_mods.at(scope))
					(live.count(sm->name) && live.at(sm->name).count(k) ? taken : not_taken)++;
			if (taken > 0 && not_taken == 0) {
				log("Bound instance %s.%s: its generate branch in `%s' is taken.\n", log_id(mod), log_id(cell), log_id(scope));
				continue;
			}
			if (taken == 0 && not_taken > 0) {
				log("Bound instance %s.%s: its generate branch in `%s' is not taken; removed.\n", log_id(mod), log_id(cell), log_id(scope));
				drop.push_back(cell);
				continue;
			}
			std::string reason = taken == 0 ?
					stringf("bind of `%s' is under a generate if/case of `%s', which is not under the top: applied unconditionally",
							log_id(cell->type), log_id(scope)) :
					stringf("bind of `%s' is under a generate if/case of `%s' taken in %d of its %d instances: applied in all",
							log_id(cell->type), log_id(scope), taken, taken + not_taken);
			if (!permissive)
				log_error("%s.  [`hierarchy -permissive` keeps it and marks the module (* sv_degraded *)]\n", reason.c_str());
			log_warning("[sv_degraded] %s.\n", reason.c_str());
			IdString attr = IdString("\\sv_degraded");
			std::string cur = mod->has_attribute(attr) ? mod->attributes.at(attr).decode_string() : std::string();
			mod->attributes[attr] = RTLIL::Const(cur.empty() ? reason : cur + "; " + reason);
		}
		for (auto c : drop)
			mod->remove(c);
	}
}

static void check_listed_binds(RTLIL::Design *design, RTLIL::Module *top, bool permissive)
{
	// instance paths (dotted, from the top) of every module, keyed both by
	// the module itself (a derived $paramod is its own module) and by its
	// source name (the bind's scope); and each path's instantiating cell
	dict<RTLIL::IdString, pool<std::string>> mpaths;
	dict<std::string, pool<std::string>> spaths;
	dict<std::string, std::pair<RTLIL::Module*, RTLIL::Cell*>> parent_of;
	std::vector<std::pair<RTLIL::Module*, std::string>> work = {{top, std::string()}};
	pool<std::string> seen;
	mpaths[top->name].insert(std::string());
	spaths[source_module_name(top->name)].insert(std::string());
	while (!work.empty()) {
		auto [mod, path] = work.back();
		work.pop_back();
		if (GetSize(path) > 4096 || !seen.insert(mod->name.str() + "@" + path).second)
			continue;
		for (auto cell : mod->cells()) {
			RTLIL::Module *sub = design->module(cell->type);
			if (!sub)
				continue;
			std::string p = (path.empty() ? "" : path + ".") + RTLIL::unescape_id(cell->name);
			mpaths[sub->name].insert(p);
			spaths[source_module_name(sub->name)].insert(p);
			parent_of[p] = {mod, cell};
			work.push_back({sub, p});
		}
	}
	std::vector<RTLIL::Module*> mods(design->modules().begin(), design->modules().end());
	for (auto mod : mods) {
		// the listed bound instances of mod, each with the paths it lists
		std::vector<std::pair<RTLIL::Cell*, pool<std::string>>> bound;
		for (auto cell : mod->cells()) {
			if (!cell->has_attribute(ID(sv_bind_instances)))
				continue;
			std::string list = cell->get_string_attribute(ID(sv_bind_instances));
			std::string scope = cell->get_string_attribute(ID(sv_bind_scope));
			cell->attributes.erase(ID(sv_bind_instances));
			cell->attributes.erase(ID(sv_bind_scope));
			pool<std::string> listed;
			std::vector<std::string> scopes;
			if (scope.empty())
				scopes.push_back(std::string());
			else if (spaths.count(scope))
				for (auto &sp : spaths.at(scope))
					scopes.push_back(sp);
			for (auto &sp : scopes)
				for (size_t b = 0; b <= list.size(); ) {
					size_t e = list.find(',', b);
					if (e == std::string::npos)
						e = list.size();
					std::string p = list.substr(b, e - b);
					if (!p.empty())
						listed.insert(sp.empty() ? p : sp + "." + p);
					b = e + 1;
				}
			{
				std::string src = source_module_name(mod->name);
				for (auto &p : listed)
					if (spaths.count(src) && !spaths.at(src).count(p))
						log_warning("bind of `%s' lists `%s', which is not an instance of `%s' under the top.\n",
								log_id(cell->type), p.c_str(), log_id(src));
			}
			cell->set_string_attribute(ID(sv_bind_instances), list);
			cell->set_string_attribute(ID(sv_bind_scope), scope.empty() ? "$unit" : scope);
			bound.push_back({cell, listed});
		}
		if (bound.empty() || !mpaths.count(mod->name))
			continue; // not under this top
		// fe186: group mod's instance paths by the bound instances that
		// apply to them; one group: drop the others; several: one copy of
		// mod per group, each instantiating cell retargeted, when every
		// parent is a module of one instance (else not exact: degraded)
		dict<std::string, std::vector<std::string>> groups;
		std::vector<std::string> order;
		for (auto &p : mpaths.at(mod->name)) {
			std::string key;
			for (int i = 0; i < GetSize(bound); i++)
				key += bound[i].second.count(p) ? '1' : '0';
			if (!groups.count(key))
				order.push_back(key);
			groups[key].push_back(p);
		}
		std::sort(order.begin(), order.end());
		bool clonable = GetSize(order) > 1;
		for (auto &key : order)
			for (auto &p : groups.at(key))
				if (p.empty() || !parent_of.count(p) || GetSize(mpaths.at(parent_of.at(p).first->name)) != 1)
					clonable = false;
		auto strip = [&](RTLIL::Module *m, const std::string &key) {
			for (int i = 0; i < GetSize(bound); i++) {
				RTLIL::Cell *c = m->cell(bound[i].first->name);
				if (!c)
					continue;
				if (key[i] == '1') {
					log("Bound instance %s.%s: bound to the listed instance(s) %s.\n", log_id(m), log_id(c),
							c->get_string_attribute(ID(sv_bind_instances)).c_str());
					c->attributes.erase(ID(sv_bind_instances));
					c->attributes.erase(ID(sv_bind_scope));
				} else {
					log("Bound instance %s.%s: not bound here (lists %s).\n", log_id(m), log_id(c),
							c->get_string_attribute(ID(sv_bind_instances)).c_str());
					m->remove(c);
				}
			}
		};
		if (GetSize(order) == 1) {
			strip(mod, order[0]);
			continue;
		}
		if (clonable) {
			for (int g = 1; g < GetSize(order); g++) {
				RTLIL::Module *copy = mod->clone();
				copy->name = design->module(mod->name.str() + "$bind" + order[g]) ? NEW_ID : RTLIL::IdString(mod->name.str() + "$bind" + order[g]);
				design->add(copy);
				for (auto &p : groups.at(order[g]))
					parent_of.at(p).second->type = copy->name;
				log("Module %s: copied as %s for the bound instance(s) of %s.\n", log_id(mod), log_id(copy), groups.at(order[g])[0].c_str());
				strip(copy, order[g]);
			}
			strip(mod, order[0]);
			continue;
		}
		for (int i = 0; i < GetSize(bound); i++) {
			RTLIL::Cell *cell = bound[i].first;
			std::string unlisted;
			int nlisted = 0;
			for (auto &p : mpaths.at(mod->name))
				if (!bound[i].second.count(p))
					unlisted += (unlisted.empty() ? "" : ", ") + (p.empty() ? std::string("(top)") : p);
				else
					nlisted++;
			std::string list = cell->get_string_attribute(ID(sv_bind_instances));
			std::string scope = cell->get_string_attribute(ID(sv_bind_scope));
			cell->attributes.erase(ID(sv_bind_instances));
			cell->attributes.erase(ID(sv_bind_scope));
			if (unlisted.empty())
				continue;
			if (nlisted == 0) {
				log("Bound instance %s.%s: not bound here (lists %s).\n", log_id(mod), log_id(cell), list.c_str());
				mod->remove(cell);
				continue;
			}
			std::string reason = stringf("bind of `%s' lists instance(s) %s of `%s' (in `%s') but is placed in every instance; "
					"also in %s", log_id(cell->type), list.c_str(), log_id(source_module_name(mod->name)),
					log_id(scope), unlisted.c_str());
			if (!permissive)
				log_error("%s.  [`hierarchy -permissive` keeps it and marks the module (* sv_degraded *)]\n", reason.c_str());
			log_warning("[sv_degraded] %s.\n", reason.c_str());
			IdString attr = IdString("\\sv_degraded");
			std::string cur = mod->has_attribute(attr) ? mod->attributes.at(attr).decode_string() : std::string();
			mod->attributes[attr] = RTLIL::Const(cur.empty() ? reason : cur + "; " + reason);
		}
	}
}

void hierarchy_clean(RTLIL::Design *design, RTLIL::Module *top, bool purge_lib)
{
	std::set<RTLIL::Module*, IdString::compare_ptr_by_name<Module>> used;
	hierarchy_worker(design, used, top, 0);

	std::vector<RTLIL::Module*> del_modules;
	for (auto mod : design->modules())
		if (used.count(mod) == 0)
			del_modules.push_back(mod);
		else {
			// Now all interface ports must have been exploded, and it is hence
			// safe to delete all of the remaining dummy interface ports:
			pool<RTLIL::Wire*> del_wires;
			for(auto wire : mod->wires()) {
				if ((wire->port_input || wire->port_output) && wire->get_bool_attribute(ID::is_interface)) {
					del_wires.insert(wire);
				}
			}
			if (del_wires.size() > 0) {
				mod->remove(del_wires);
				mod->fixup_ports();
			}
		}

	int del_counter = 0;
	for (auto mod : del_modules) {
		if (!purge_lib && mod->get_blackbox_attribute())
			continue;
		log("Removing unused module `%s'.\n", mod->name);
		design->remove(mod);
		del_counter++;
	}

	log("Removed %d unused modules.\n", del_counter);
}

bool set_keep_print(std::map<RTLIL::Module*, bool> &cache, RTLIL::Module *mod)
{
	if (cache.count(mod) == 0) {
		cache[mod] = false;
		for (auto c : mod->cells()) {
			RTLIL::Module *m = mod->design->module(c->type);
			if ((m != nullptr && set_keep_print(cache, m)) || c->type == ID($print)) {
				cache[mod] = true;
				break;
			}
		}
	}
	return cache[mod];
}

bool set_keep_assert(std::map<RTLIL::Module*, bool> &cache, RTLIL::Module *mod)
{
	if (cache.count(mod) == 0) {
		cache[mod] = false;
		for (auto c : mod->cells()) {
			RTLIL::Module *m = mod->design->module(c->type);
			if ((m != nullptr && set_keep_assert(cache, m)) || c->type.in(ID($check), ID($assert), ID($assume), ID($live), ID($fair), ID($cover))) {
				cache[mod] = true;
				break;
			}
		}
	}
	return cache[mod];
}

int find_top_mod_score(Design *design, Module *module, dict<Module*, int> &db)
{
	if (db.count(module) == 0) {
		int score = 0;
		db[module] = 0;
		for (auto cell : module->cells()) {
			std::string celltype = cell->type.str();
			// Is this an array instance
			if (celltype.compare(0, strlen("$array:"), "$array:") == 0)
				celltype = basic_cell_type(celltype);
			// Is this cell a module instance?
			auto instModule = design->module(celltype);
			// If there is no instance for this, issue a warning.
			if (instModule != nullptr) {
				score = max(score, find_top_mod_score(design, instModule, db) + 1);
			}
		}
		db[module] = score;
	}
	return db.at(module);
}

RTLIL::Module *check_if_top_has_changed(Design *design, Module *top_mod)
{
	if(top_mod != NULL && top_mod->get_bool_attribute(ID::initial_top))
		return top_mod;
	else {
		for (auto mod : design->modules()) {
			// (fe197: never a module about to be deleted)
			if (mod->get_bool_attribute(ID::top) && !mod->get_bool_attribute(ID::to_delete)) {
				return mod;
			}
		}
	}
	return NULL;
}

// Find a matching wire for an implicit port connection; traversing generate block scope
RTLIL::Wire *find_implicit_port_wire(Module *module, Cell *cell, const std::string& port)
{
	const std::string &cellname = cell->name.str();
	size_t idx = cellname.size();
	while ((idx = cellname.find_last_of('.', idx-1)) != std::string::npos) {
		Wire *found = module->wire(cellname.substr(0, idx+1) + port.substr(1));
		if (found != nullptr)
			return found;
	}
	return module->wire(port);
}

struct HierarchyPass : public Pass {
	HierarchyPass() : Pass("hierarchy", "check, expand and clean up design hierarchy") { }
	void help() override
	{
		//   |---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|---v---|
		log("\n");
		log("    hierarchy [-check] [-top <module>]\n");
		log("    hierarchy -generate <cell-types> <port-decls>\n");
		log("\n");
		log("In parametric designs, a module might exists in several variations with\n");
		log("different parameter values. This pass looks at all modules in the current\n");
		log("design and re-runs the language frontends for the parametric modules as\n");
		log("needed. It also resolves assignments to wired logic data types (wand/wor),\n");
		log("resolves positional module parameters, unrolls array instances, and more.\n");
		log("\n");
		log("    -permissive\n");
		log("        with -check: a missing module is a warning + blackbox (parent marked\n");
		log("        (* sv_degraded *)) instead of an error.\n");
		log("\n");
		log("    -check\n");
		log("        also check the design hierarchy. this generates an error when\n");
		log("        an unknown module is used as cell type.\n");
		log("\n");
		log("    -simcheck\n");
		log("        like -check, but also throw an error if blackbox modules are\n");
		log("        instantiated, and throw an error if the design has no top module.\n");
		log("\n");
		log("    -smtcheck\n");
		log("        like -simcheck, but allow smtlib2_module modules.\n");
		log("\n");
		log("    -purge_lib\n");
		log("        by default the hierarchy command will not remove library (blackbox)\n");
		log("        modules. use this option to also remove unused blackbox modules.\n");
		log("\n");
		log("    -libdir <directory>\n");
		log("        search for files named <module_name>.v in the specified directory\n");
		log("        for unknown modules and automatically run read_verilog for each\n");
		log("        unknown module.\n");
		log("\n");
		log("    -keep_positionals\n");
		log("        per default this pass also converts positional arguments in cells\n");
		log("        to arguments using port names. This option disables this behavior.\n");
		log("\n");
		log("    -keep_portwidths\n");
		log("        per default this pass adjusts the port width on cells that are\n");
		log("        module instances when the width does not match the module port. This\n");
		log("        option disables this behavior.\n");
		log("\n");
		log("    -nodefaults\n");
		log("        do not resolve input port default values\n");
		log("\n");
		log("    -nokeep_prints\n");
		log("        per default this pass sets the \"keep\" attribute on all modules\n");
		log("        that directly or indirectly display text on the terminal.\n");
		log("        This option disables this behavior.\n");
		log("\n");
		log("    -nokeep_asserts\n");
		log("        per default this pass sets the \"keep\" attribute on all modules\n");
		log("        that directly or indirectly contain one or more formal properties.\n");
		log("        This option disables this behavior.\n");
		log("\n");
		log("    -top <module>\n");
		log("        use the specified top module to build the design hierarchy. Modules\n");
		log("        outside this tree (unused modules) are removed.\n");
		log("\n");
		log("        when the -top option is used, the 'top' attribute will be set on the\n");
		log("        specified top module. otherwise a module with the 'top' attribute set\n");
		log("        will implicitly be used as top module, if such a module exists.\n");
		log("\n");
		log("    -auto-top\n");
		log("        automatically determine the top of the design hierarchy and mark it.\n");
		log("\n");
		log("    -chparam name value \n");
		log("       elaborate the top module using this parameter value. Modules on which\n");
		log("       this parameter does not exist may cause a warning message to be output.\n");
		log("       This option can be specified multiple times to override multiple\n");
		log("       parameters. String values must be passed in double quotes (\").\n");
		log("\n");
		log("In -generate mode this pass generates blackbox modules for the given cell\n");
		log("types (wildcards supported). For this the design is searched for cells that\n");
		log("match the given types and then the given port declarations are used to\n");
		log("determine the direction of the ports. The syntax for a port declaration is:\n");
		log("\n");
		log("    {i|o|io}[@<num>]:<portname>\n");
		log("\n");
		log("Input ports are specified with the 'i' prefix, output ports with the 'o'\n");
		log("prefix and inout ports with the 'io' prefix. The optional <num> specifies\n");
		log("the position of the port in the parameter list (needed when instantiated\n");
		log("using positional arguments). When <num> is not specified, the <portname> can\n");
		log("also contain wildcard characters.\n");
		log("\n");
		log("This pass ignores the current selection and always operates on all modules\n");
		log("in the current design.\n");
		log("\n");
	}
	void execute(std::vector<std::string> args, RTLIL::Design *design) override
	{
		hier_interface_rounds.clear();
		// a `bind` whose target module was never read: its instances would
		// silently vanish (frontends/ast/ast.cc apply_binds)
		{
			std::string pending = design->scratchpad_get_string("verilog.pending_binds");
			// loud, not fatal: a property file read without its RTL (the
			// conformance ladder reads caliptra's fv_* files standalone)
			// legitimately has nothing to bind into
			if (!pending.empty())
				log_warning("bind target module(s) %s are not in the design: their bound instances are NOT attached.\n",
						pending.c_str());
		}
		log_header(design, "Executing HIERARCHY pass (managing design hierarchy).\n");

		bool flag_check = false;
		hierarchy_permissive = false;
		bool flag_simcheck = false;
		bool flag_smtcheck = false;
		bool purge_lib = false;
		RTLIL::Module *top_mod = NULL;
		std::string load_top_mod;
		std::vector<std::string> libdirs;

		bool auto_top_mode = false;
		bool generate_mode = false;
		bool keep_positionals = false;
		bool keep_portwidths = false;
		bool nodefaults = false;
		bool nokeep_prints = false;
		bool nokeep_asserts = false;
		std::vector<std::string> generate_cells;
		std::vector<generate_port_decl_t> generate_ports;
		std::map<std::string, std::string> parameters;

		size_t argidx;
		for (argidx = 1; argidx < args.size(); argidx++)
		{
			if (args[argidx] == "-generate" && !flag_check && !flag_simcheck && !flag_smtcheck && !top_mod) {
				generate_mode = true;
				log("Entering generate mode.\n");
				while (++argidx < args.size()) {
					const char *p = args[argidx].c_str();
					generate_port_decl_t decl;
					if (p[0] == 'i' && p[1] == 'o')
						decl.input = true, decl.output = true, p += 2;
					else if (*p == 'i')
						decl.input = true, decl.output = false, p++;
					else if (*p == 'o')
						decl.input = false, decl.output = true, p++;
					else
						goto is_celltype;
					if (*p == '@') {
						char *endptr;
						decl.index = strtol(++p, &endptr, 10);
						if (decl.index < 1)
							goto is_celltype;
						p = endptr;
					} else
						decl.index = 0;
					if (*(p++) != ':')
						goto is_celltype;
					if (*p == 0)
						goto is_celltype;
					decl.portname = p;
					log("Port declaration: %s", decl.input ? decl.output ? "inout" : "input" : "output");
					if (decl.index >= 1)
						log(" [at position %d]", decl.index);
					log(" %s\n", decl.portname);
					generate_ports.push_back(decl);
					continue;
				is_celltype:
					log("Celltype: %s\n", args[argidx]);
					generate_cells.push_back(RTLIL::unescape_id(args[argidx]));
				}
				continue;
			}
			if (args[argidx] == "-check") {
				flag_check = true;
				continue;
			}
			if (args[argidx] == "-permissive") {
				hierarchy_permissive = true;
				continue;
			}
			if (args[argidx] == "-simcheck") {
				flag_simcheck = true;
				continue;
			}
			if (args[argidx] == "-smtcheck") {
				flag_smtcheck = true;
				continue;
			}
			if (args[argidx] == "-purge_lib") {
				purge_lib = true;
				continue;
			}
			if (args[argidx] == "-keep_positionals") {
				keep_positionals = true;
				continue;
			}
			if (args[argidx] == "-keep_portwidths") {
				keep_portwidths = true;
				continue;
			}
			if (args[argidx] == "-nodefaults") {
				nodefaults = true;
				continue;
			}
			if (args[argidx] == "-nokeep_prints") {
				nokeep_prints = true;
				continue;
			}
			if (args[argidx] == "-nokeep_asserts") {
				nokeep_asserts = true;
				continue;
			}
			if (args[argidx] == "-libdir" && argidx+1 < args.size()) {
				libdirs.push_back(args[++argidx]);
				continue;
			}
			if (args[argidx] == "-top") {
				if (++argidx >= args.size())
					log_cmd_error("Option -top requires an additional argument!\n");
				load_top_mod = args[argidx];
				continue;
			}
			if (args[argidx] == "-auto-top") {
				auto_top_mode = true;
				continue;
			}
			if (args[argidx] == "-chparam"  && argidx+2 < args.size()) {
				const std::string &key = args[++argidx];
				const std::string &value = args[++argidx];
				auto r = parameters.emplace(key, value);
				if (!r.second) {
					log_warning("-chparam %s already specified: overwriting.\n", key);
					r.first->second = value;
				}
				continue;
			}
			break;
		}
		extra_args(args, argidx, design, false);

		if (!load_top_mod.empty())
		{
			IdString top_name = RTLIL::escape_id(load_top_mod);
			IdString abstract_id = "$abstract" + RTLIL::escape_id(load_top_mod);
			top_mod = design->module(top_name);

			dict<RTLIL::IdString, RTLIL::Const> top_parameters;
			if ((top_mod == nullptr && design->module(abstract_id)) || top_mod != nullptr) {
				for (auto &para : parameters) {
					SigSpec sig_value;
					if (!RTLIL::SigSpec::parse(sig_value, NULL, para.second))
						log_cmd_error("Can't decode value '%s'!\n", para.second);
					RTLIL::Const c = sig_value.as_const();
					c.tag_bare_integer_const(para.second);
					top_parameters[RTLIL::escape_id(para.first)] = c;
				}
			}

			if (top_mod == nullptr && design->module(abstract_id))
				top_mod = design->module(design->module(abstract_id)->derive(design, top_parameters));
			else if (top_mod != nullptr && !top_parameters.empty())
				top_mod = design->module(top_mod->derive(design, top_parameters));

			if (top_mod != nullptr && top_mod->name != top_name) {
				Module *m = top_mod->clone();
				m->name = top_name;
				Module *old_mod = design->module(top_name);
				if (old_mod)
					design->remove(old_mod);
				design->add(m);
				top_mod = m;
			}
		}

		bool verific_mod = false;
#ifdef YOSYS_ENABLE_VERIFIC
		verific_mod = verific_import_pending;
#endif

		if (top_mod == nullptr && !load_top_mod.empty()) {
#ifdef YOSYS_ENABLE_VERIFIC
			if (verific_import_pending) {
				load_top_mod = verific_import(design, parameters, load_top_mod);
				top_mod = design->module(RTLIL::escape_id(load_top_mod));
			}
#endif
			if (top_mod == NULL)
				log_cmd_error("Module `%s' not found!\n", load_top_mod);
		} else {
#ifdef YOSYS_ENABLE_VERIFIC
			if (verific_import_pending)
				verific_import(design, parameters);
#endif
		}

		if (generate_mode) {
			generate(design, generate_cells, generate_ports);
			return;
		}

		log_push();

		if (top_mod == nullptr)
			for (auto mod : design->modules())
				if (mod->get_bool_attribute(ID::top)) {
					log("Attribute `top' found on module `%s'. Setting top module to %s.\n", mod, mod);
					top_mod = mod;
				}

		if (top_mod == nullptr)
		{
			std::vector<IdString> abstract_ids;
			for (auto module : design->modules())
				if (module->name.begins_with("$abstract"))
					abstract_ids.push_back(module->name);
			for (auto abstract_id : abstract_ids)
				design->module(abstract_id)->derive(design, {});
			for (auto abstract_id : abstract_ids)
				design->remove(design->module(abstract_id));
		}

		if (top_mod == nullptr && auto_top_mode) {
			log_header(design, "Finding top of design hierarchy..\n");
			dict<Module*, int> db;
			for (Module *mod : design->selected_modules()) {
				int score = find_top_mod_score(design, mod, db);
				log("root of %3d design levels: %-20s\n", score, mod);
				if (!top_mod || score > db[top_mod])
					top_mod = mod;
			}
			if (top_mod != nullptr)
				log("Automatically selected %s as design top module.\n", top_mod);
		}

		if (top_mod != nullptr && top_mod->name.begins_with("$abstract")) {
			IdString top_name = top_mod->name.substr(strlen("$abstract"));

			dict<RTLIL::IdString, RTLIL::Const> top_parameters;
			for (auto &para : parameters) {
				SigSpec sig_value;
				if (!RTLIL::SigSpec::parse(sig_value, NULL, para.second))
					log_cmd_error("Can't decode value '%s'!\n", para.second);
				RTLIL::Const c = sig_value.as_const();
				c.tag_bare_integer_const(para.second);
				top_parameters[RTLIL::escape_id(para.first)] = c;
			}

			top_mod = design->module(top_mod->derive(design, top_parameters));

			if (top_mod != nullptr && top_mod->name != top_name) {
				Module *m = top_mod->clone();
				m->name = top_name;
				Module *old_mod = design->module(top_name);
				if (old_mod)
					design->remove(old_mod);
				design->add(m);
				top_mod = m;
			}
		}

		if ((flag_simcheck || flag_smtcheck) && top_mod == nullptr)
			log_error("Design has no top module.\n");

		if (top_mod != NULL) {
			for (auto mod : design->modules())
				if (mod == top_mod)
					mod->attributes[ID::initial_top] = RTLIL::Const(1);
				else
					mod->attributes.erase(ID::initial_top);
		}

		bool did_something = true;
		while (did_something)
		{
			did_something = false;

			std::set<RTLIL::Module*, IdString::compare_ptr_by_name<Module>> used_modules;
			if (top_mod != NULL) {
				log_header(design, "Analyzing design hierarchy..\n");
				hierarchy_worker(design, used_modules, top_mod, 0);
			} else {
				for (auto mod : design->modules())
					used_modules.insert(mod);
			}

			pool<RTLIL::Module*> used_pool(used_modules.begin(), used_modules.end());
			pool<RTLIL::Module*> elaborated;
			if (top_mod != NULL)
				elaborated_modules(design, elaborated, top_mod);
			for (auto module : used_modules) {
				if (top_mod != NULL && !elaborated.count(module))
					continue;
				if (expand_module(design, module, flag_check, flag_simcheck, flag_smtcheck, libdirs, top_mod ? &used_pool : nullptr))
					did_something = true;
			}


			// The top module might have changed if interface instances have been detected in it:
			RTLIL::Module *tmp_top_mod = check_if_top_has_changed(design, top_mod);
			if (tmp_top_mod != NULL) {
				if (tmp_top_mod != top_mod){
					top_mod = tmp_top_mod;
					top_mod->attributes[ID::initial_top] = RTLIL::Const(1);
					did_something = true;
				}
			}

			// Delete modules marked as 'to_delete':
			std::vector<RTLIL::Module *> modules_to_delete;
			for(auto mod : design->modules()) {
				if (mod->get_bool_attribute(ID::to_delete)) {
					modules_to_delete.push_back(mod);
				}
			}
			for(size_t i=0; i<modules_to_delete.size(); i++) {
				design->remove(modules_to_delete[i]);
			}
		}


		if (top_mod != NULL) {
			log_header(design, "Analyzing design hierarchy..\n");
			hierarchy_clean(design, top_mod, purge_lib);
			check_guarded_binds(design, top_mod, hierarchy_permissive);
			check_listed_binds(design, top_mod, hierarchy_permissive);
			// fe187b: drop the provisional [sv_bind_unplaced] reasons of the
			// modules whose bound instances both checks have now decided
			for (auto mod : design->modules()) {
				IdString attr = IdString("\\sv_degraded");
				if (!mod->has_attribute(attr))
					continue;
				bool pending = false;
				for (auto c : mod->cells())
					if (c->has_attribute(ID(sv_bind_guard)) || c->has_attribute(ID(sv_bind_instances)))
						pending = true;
				if (pending)
					continue;
				std::string cur = mod->attributes.at(attr).decode_string(), kept;
				for (size_t b = 0; b <= cur.size(); ) {
					size_t e = cur.find("; ", b);
					if (e == std::string::npos)
						e = cur.size();
					std::string r = cur.substr(b, e - b);
					if (!r.empty() && r.rfind("[sv_bind_unplaced]", 0) != 0)
						kept += (kept.empty() ? "" : "; ") + r;
					b = e + 2;
				}
				if (kept.empty())
					mod->attributes.erase(attr);
				else if (kept != cur)
					mod->attributes[attr] = RTLIL::Const(kept);
			}
		}

		if (top_mod != NULL) {
			for (auto mod : design->modules()) {
				if (mod == top_mod)
					mod->attributes[ID::top] = RTLIL::Const(1);
				else
					mod->attributes.erase(ID::top);
				mod->attributes.erase(ID::initial_top);
			}
		}

		if (!nokeep_prints) {
			std::map<RTLIL::Module*, bool> cache;
			for (auto mod : design->modules())
				if (set_keep_print(cache, mod)) {
					log("Module %s directly or indirectly displays text -> setting \"keep\" attribute.\n", mod);
					mod->set_bool_attribute(ID::keep);
				}
		}

		if (!nokeep_asserts) {
			std::map<RTLIL::Module*, bool> cache;
			for (auto mod : design->modules())
				if (set_keep_assert(cache, mod)) {
					log("Module %s directly or indirectly contains formal properties -> setting \"keep\" attribute.\n", mod);
					mod->set_bool_attribute(ID::keep);
				}
		}

		if (flag_simcheck || flag_smtcheck) {
			for (auto mod : design->modules()) {
				for (auto cell : mod->cells()) {
					if (!cell->type.in(ID($check), ID($assert), ID($assume), ID($live), ID($fair), ID($cover)))
						continue;
					if (!cell->has_attribute(ID(unsupported_sva)))
						continue;

					auto src = cell->get_src_attribute();

					if (!src.empty())
						src += ": ";

					log_error("%sProperty `%s' in module `%s' uses unsupported SVA constructs. See frontend warnings for details, run `chformal -remove a:unsupported_sva' to ignore.\n",
						src, cell->name.unescape(), mod->name.unescape());
				}
			}
		}

		if (!keep_positionals)
		{
			std::set<RTLIL::Module*> pos_mods;
			std::map<std::pair<RTLIL::Module*,int>, RTLIL::IdString> pos_map;
			std::vector<std::pair<RTLIL::Module*,RTLIL::Cell*>> pos_work;

			for (auto mod : design->modules())
			for (auto cell : mod->cells()) {
				RTLIL::Module *cell_mod = design->module(cell->type);
				if (cell_mod == nullptr)
					continue;
				for (auto &conn : cell->connections())
					if (conn.first[0] == '$' && '0' <= conn.first[1] && conn.first[1] <= '9') {
						pos_mods.insert(design->module(cell->type));
						pos_work.push_back(std::pair<RTLIL::Module*,RTLIL::Cell*>(mod, cell));
						break;
					}

				pool<std::pair<IdString, IdString>> params_rename;
				for (const auto &p : cell->parameters) {
					int id;
					if (read_id_num(p.first, &id)) {
						if (id <= 0 || id > GetSize(cell_mod->avail_parameters)) {
							log("  Failed to map positional parameter %d of cell %s.%s (%s).\n",
									id, mod, cell, cell->type.unescape());
						} else {
							params_rename.insert(std::make_pair(p.first, cell_mod->avail_parameters[id - 1]));
						}
					}
				}
				for (const auto &p : params_rename) {
					cell->setParam(p.second, cell->getParam(p.first));
					cell->unsetParam(p.first);
				}
			}

			for (auto module : pos_mods)
			for (auto wire : module->wires()) {
				if (wire->port_id > 0)
					pos_map[std::pair<RTLIL::Module*,int>(module, wire->port_id)] = wire->name;
			}

			for (auto &work : pos_work) {
				RTLIL::Module *module = work.first;
				RTLIL::Cell *cell = work.second;
				log("Mapping positional arguments of cell %s.%s (%s).\n",
						module, cell, cell->type.unescape());
				dict<RTLIL::IdString, RTLIL::SigSpec> new_connections;
				for (auto &conn : cell->connections()) {
					int id;
					if (read_id_num(conn.first, &id)) {
						std::pair<RTLIL::Module*,int> key(design->module(cell->type), id);
						if (pos_map.count(key) == 0) {
							log("  Failed to map positional argument %d of cell %s.%s (%s).\n",
									id, module, cell, cell->type.unescape());
							new_connections[conn.first] = conn.second;
						} else
							new_connections[pos_map.at(key)] = conn.second;
					} else
						new_connections[conn.first] = conn.second;
				}
				cell->connections_ = new_connections;
			}
		}

		// Determine default values
		dict<IdString, dict<IdString, Const>> defaults_db;
		if (!nodefaults)
		{
			for (auto module : design->modules())
				for (auto wire : module->wires())
					if (wire->port_input && wire->attributes.count(ID::defaultvalue))
						defaults_db[module->name][wire->name] = wire->attributes.at(ID::defaultvalue);
		}
		// Process SV implicit wildcard port connections
		std::set<Module*> blackbox_derivatives;
		std::vector<Module*> design_modules = design->modules();

		for (auto module : design_modules)
		{
			for (auto cell : module->cells())
			{
				if (!cell->get_bool_attribute(ID::wildcard_port_conns))
					continue;
				Module *m = design->module(cell->type);

				if (m == nullptr)
					log_error("Cell %s.%s (%s) has implicit port connections but the module it instantiates is unknown.\n",
							module, cell, cell->type.unescape());

				// Need accurate port widths for error checking; so must derive blackboxes with dynamic port widths
				if (m->get_blackbox_attribute() && !cell->parameters.empty() && m->get_bool_attribute(ID::dynports)) {
					IdString new_m_name = m->derive(design, cell->parameters, true);
					if (new_m_name.empty())
						continue;
					if (new_m_name != m->name) {
						m = design->module(new_m_name);
						blackbox_derivatives.insert(m);
					}
				}

				auto old_connections = cell->connections();
				for (auto wire : m->wires()) {
					// Find ports of the module that aren't explicitly connected
					if (!wire->port_input && !wire->port_output)
						continue;
					if (old_connections.count(wire->name))
						continue;
					// fe167: an upward reference resolved into an input
					// port (`kv.clk' of a checker bound into kv with
					// `.*'): flatten connects it to its target
					if (wire->attributes.count(ID(sv_upward_ref)))
						continue;
					// Make sure a wire of correct name exists in the parent
					Wire* parent_wire = find_implicit_port_wire(module, cell, wire->name.str());

					// Missing wires are OK when a default value is set
					if (!nodefaults && parent_wire == nullptr && defaults_db.count(cell->type) && defaults_db.at(cell->type).count(wire->name))
						continue;

					if (parent_wire == nullptr)
						log_error("No matching wire for implicit port connection `%s' of cell %s.%s (%s).\n",
								wire, module, cell, cell->type.unescape());
					if (parent_wire->width != wire->width)
						log_error("Width mismatch between wire (%d bits) and port (%d bits) for implicit port connection `%s' of cell %s.%s (%s).\n",
								parent_wire->width, wire->width,
								wire, module, cell, cell->type.unescape());
					cell->setPort(wire->name, parent_wire);
				}
				cell->attributes.erase(ID::wildcard_port_conns);
			}
		}

		if (!nodefaults)
		{
			for (auto module : design->modules())
				for (auto cell : module->cells())
				{
					if (defaults_db.count(cell->type) == 0)
						continue;

					if (keep_positionals) {
						bool found_positionals = false;
						for (auto &conn : cell->connections())
							if (conn.first[0] == '$' && '0' <= conn.first[1] && conn.first[1] <= '9')
								found_positionals = true;
						if (found_positionals)
							continue;
					}

					for (auto &it : defaults_db.at(cell->type))
						if (!cell->hasPort(it.first))
							cell->setPort(it.first, it.second);
				}
		}

		for (auto module : design_modules)
		{
			pool<Wire*> wand_wor_index;
			dict<Wire*, SigSpec> wand_map, wor_map;
			vector<SigSig> new_connections;

			for (auto wire : module->wires())
			{
				if (wire->get_bool_attribute(ID::wand)) {
					wand_map[wire] = SigSpec();
					wand_wor_index.insert(wire);
				}
				if (wire->get_bool_attribute(ID::wor)) {
					wor_map[wire] = SigSpec();
					wand_wor_index.insert(wire);
				}
			}

			for (auto &conn : module->connections())
			{
				SigSig new_conn;
				int cursor = 0;

				for (auto c : conn.first.chunks())
				{
					Wire *w = c.wire;
					SigSpec rhs = conn.second.extract(cursor, GetSize(c));

					if (wand_wor_index.count(w) == 0) {
						new_conn.first.append(c);
						new_conn.second.append(rhs);
					} else {
						if (wand_map.count(w)) {
							SigSpec sig = SigSpec(State::S1, GetSize(w));
							sig.replace(c.offset, rhs);
							wand_map.at(w).append(sig);
						} else {
							SigSpec sig = SigSpec(State::S0, GetSize(w));
							sig.replace(c.offset, rhs);
							wor_map.at(w).append(sig);
						}
					}
					cursor += GetSize(c);
				}
				new_connections.push_back(new_conn);
			}
			module->new_connections(new_connections);

			for (auto cell : module->cells())
			{
				if (!cell->known())
					continue;

				for (auto &conn : cell->connections())
				{
					if (!cell->output(conn.first))
						continue;

					SigSpec new_sig;
					bool update_port = false;

					for (auto c : conn.second.chunks())
					{
						Wire *w = c.wire;

						if (wand_wor_index.count(w) == 0) {
							new_sig.append(c);
							continue;
						}

						Wire *t = module->addWire(NEW_ID, GetSize(c));
						new_sig.append(t);
						update_port = true;

						if (wand_map.count(w)) {
							SigSpec sig = SigSpec(State::S1, GetSize(w));
							sig.replace(c.offset, t);
							wand_map.at(w).append(sig);
						} else {
							SigSpec sig = SigSpec(State::S0, GetSize(w));
							sig.replace(c.offset, t);
							wor_map.at(w).append(sig);
						}
					}

					if (update_port)
						cell->setPort(conn.first, new_sig);
				}
			}

			for (auto w : wand_wor_index)
			{
				bool wand = wand_map.count(w);
				SigSpec sigs = wand ? wand_map.at(w) : wor_map.at(w);

				if (GetSize(sigs) == 0)
					continue;

				if (GetSize(w) == 1) {
					if (wand)
						module->addReduceAnd(NEW_ID, sigs, w);
					else
						module->addReduceOr(NEW_ID, sigs, w);
					continue;
				}

				SigSpec s = sigs.extract(0, GetSize(w));
				for (int i = GetSize(w); i < GetSize(sigs); i += GetSize(w)) {
					if (wand)
						s = module->And(NEW_ID, s, sigs.extract(i, GetSize(w)));
					else
						s = module->Or(NEW_ID, s, sigs.extract(i, GetSize(w)));
				}
				module->connect(w, s);
			}

			for (auto cell : module->cells())
			{
				Module *m = design->module(cell->type);

				if (m == nullptr)
					continue;

				bool boxed_params = false;
				if (m->get_blackbox_attribute() && !cell->parameters.empty()) {
					if (m->get_bool_attribute(ID::dynports)) {
						IdString new_m_name = m->derive(design, cell->parameters, true);
						if (new_m_name.empty())
							continue;
						if (new_m_name != m->name) {
							m = design->module(new_m_name);
							blackbox_derivatives.insert(m);
						}
					} else {
						boxed_params = true;
					}
				}

				for (auto &conn : cell->connections())
				{
					Wire *w = m->wire(conn.first);

					if (w == nullptr || w->port_id == 0)
						continue;

					if (GetSize(conn.second) == 0)
						continue;

					SigSpec sig = conn.second;

					bool resize_widths = !keep_portwidths && GetSize(w) != GetSize(conn.second);
					if (resize_widths && verific_mod && boxed_params)
						log_debug("Ignoring width mismatch on %s.%s.%s from verific, is port width parametrizable?\n",
								module, cell, conn.first.unescape()
						);
					else if (resize_widths) {
						if (GetSize(w) < GetSize(conn.second))
						{
							int n = GetSize(conn.second) - GetSize(w);
							if (!w->port_input && w->port_output)
							{
								RTLIL::SigSpec out = sig.extract(0, GetSize(w));
								out.extend_u0(GetSize(sig), w->is_signed);
								module->connect(sig.extract(GetSize(w), n), out.extract(GetSize(w), n));
							}
							sig.remove(GetSize(w), n);
						}
						else
						{
							int n = GetSize(w) - GetSize(conn.second);
							if (w->port_input && !w->port_output)
								sig.extend_u0(GetSize(w), sig.is_wire() && sig.as_wire()->is_signed);
							else
								sig.append(module->addWire(NEW_ID, n));
						}

						if (!conn.second.is_fully_const() || !w->port_input || w->port_output)
							log_warning("Resizing cell port %s.%s.%s from %d bits to %d bits.\n", module, cell,
									conn.first.unescape(), GetSize(conn.second), GetSize(sig));
						cell->setPort(conn.first, sig);
					}

					if (w->port_output && !w->port_input && sig.has_const())
						log_error("Output port %s.%s.%s (%s) is connected to constants: %s\n",
								module, cell, conn.first.unescape(), cell->type.unescape(), log_signal(sig));
				}
			}
		}

		// proc took the inputs of a module that was not instantiated then for
		// free ones, at an assertion after a delay; an instance drives them
		for (auto module : design->modules())
			for (auto cell : module->cells()) {
				RTLIL::Module *tpl = design->module(cell->type);
				if (tpl == nullptr || !tpl->has_attribute(ID(sv_init_free_inputs)))
					continue;
				std::string entry = stringf("assertion after a delay in %s reads an input that proc took for a free one @%s",
						log_id(tpl), tpl->get_string_attribute(ID(sv_init_free_inputs)).c_str());
				std::string cur = module->get_string_attribute(ID(sv_degraded));
				if (cur.find(entry) != std::string::npos)
					continue;
				log_warning("[sv_degraded] Module `%s' instantiates `%s', where proc took an input for a free one at an assertion after a delay.\n",
						log_id(module), log_id(tpl));
				module->set_string_attribute(ID(sv_degraded), cur.empty() ? entry : cur + "; " + entry);
			}

		for (auto module : blackbox_derivatives)
			design->remove(module);

		log_pop();
	}
} HierarchyPass;

PRIVATE_NAMESPACE_END
