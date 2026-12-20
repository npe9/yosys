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
 *  ---
 *
 *  This is the AST frontend library.
 *
 *  The AST frontend library is not a frontend on its own but provides an
 *  abstract syntax tree (AST) abstraction for the open source Verilog frontend
 *  at frontends/verilog.
 *
 *
 */

#include "kernel/yosys.h"
#include "libs/sha1/sha1.h"
#include "ast.h"

YOSYS_NAMESPACE_BEGIN

using namespace AST;
using namespace AST_INTERNAL;

// instantiate global variables (public API)
namespace AST {
	bool sv_mode_but_global_and_used_for_literally_one_condition;
	bool flag_permissive = false;

	void degrade_impl(const LogSourceLocation &loc, const std::string &reason_in, bool warn_only)
	{
		std::string reason = reason_in;
		while (!reason.empty() && (reason.back() == '\n' || reason.back() == ' '))
			reason.pop_back();
		if (!flag_permissive && !warn_only)
			log_file_error(loc, "%s  [a frontend degradation: `read_verilog -permissive` accepts it with a warning and marks the module (* sv_degraded *)]\n", reason.c_str());
		log_file_warning(loc, "[sv_degraded] %s\n", reason.c_str());
		std::string where = loc.filename.empty() ? std::string("?") : stringf("%s:%d", loc.filename.c_str(), loc.start_line);
		std::string entry = reason + " @" + where;
		IdString attr = IdString("\\sv_degraded");
		if (current_module) {
			std::string cur;
			if (current_module->attributes.count(attr))
				cur = current_module->attributes.at(attr).decode_string();
			current_module->attributes[attr] = RTLIL::Const(cur.empty() ? entry : cur + "; " + entry);
		} else if (current_ast_mod) {
			std::string cur;
			auto it = current_ast_mod->attributes.find(attr);
			if (it != current_ast_mod->attributes.end() && it->second)
				cur = it->second->str;
			current_ast_mod->attributes[attr] = AstNode::mkconst_str(current_ast_mod->location, cur.empty() ? entry : cur + "; " + entry);
		}
	}
	bool keep_sva_cells;
	int sv_std_year;
	unsigned long long astnodes = 0;
	unsigned long long astnode_count() { return astnodes; }
}

// instantiate global variables (private API)
namespace AST_INTERNAL {
	bool flag_nodisplay, flag_dump_ast1, flag_dump_ast2, flag_no_dump_ptr, flag_dump_vlog1, flag_dump_vlog2, flag_dump_rtlil, flag_nolatches, flag_nomeminit;
	bool flag_nomem2reg, flag_mem2reg, flag_noblackbox, flag_lib, flag_nowb, flag_noopt, flag_icells, flag_pwires, flag_autowire;
	AstNode *current_ast, *current_ast_mod;
	std::map<std::string, AstNode*> current_scope;
	const dict<RTLIL::SigBit, RTLIL::SigBit> *genRTLIL_subst_ptr = NULL;
	RTLIL::SigSpec ignoreThisSignalsInInitial;
	AstNode *current_always, *current_top_block, *current_block, *current_block_child;
	Module *current_module;
	bool current_always_clocked;
	bool current_sva_context;
	dict<std::string, int> current_memwr_count;
	dict<std::string, pool<int>> current_memwr_visible;
}

// convert node types to string
std::string AST::type2str(AstNodeType type)
{
	switch (type)
	{
#define X(_item) case _item: return #_item;
	X(AST_NONE)
	X(AST_DESIGN)
	X(AST_MODULE)
	X(AST_TASK)
	X(AST_FUNCTION)
	X(AST_DPI_FUNCTION)
	X(AST_WIRE)
	X(AST_MEMORY)
	X(AST_AUTOWIRE)
	X(AST_PARAMETER)
	X(AST_LOCALPARAM)
	X(AST_DEFPARAM)
	X(AST_PARASET)
	X(AST_ARGUMENT)
	X(AST_RANGE)
	X(AST_MULTIRANGE)
	X(AST_CONSTANT)
	X(AST_REALVALUE)
	X(AST_CELLTYPE)
	X(AST_IDENTIFIER)
	X(AST_PREFIX)
	X(AST_ASSERT)
	X(AST_ASSUME)
	X(AST_LIVE)
	X(AST_FAIR)
	X(AST_COVER)
	X(AST_ENUM)
	X(AST_ENUM_ITEM)
	X(AST_FCALL)
	X(AST_TO_BITS)
	X(AST_TO_SIGNED)
	X(AST_TO_UNSIGNED)
	X(AST_SELFSZ)
	X(AST_CAST_SIZE)
	X(AST_CONCAT)
	X(AST_REPLICATE)
	X(AST_ASSIGN_PATTERN)
	X(AST_BIT_NOT)
	X(AST_BIT_AND)
	X(AST_BIT_OR)
	X(AST_BIT_XOR)
	X(AST_BIT_XNOR)
	X(AST_REDUCE_AND)
	X(AST_REDUCE_OR)
	X(AST_REDUCE_XOR)
	X(AST_REDUCE_XNOR)
	X(AST_REDUCE_BOOL)
	X(AST_SHIFT_LEFT)
	X(AST_SHIFT_RIGHT)
	X(AST_SHIFT_SLEFT)
	X(AST_SHIFT_SRIGHT)
	X(AST_SHIFTX)
	X(AST_SHIFT)
	X(AST_LT)
	X(AST_LE)
	X(AST_EQ)
	X(AST_NE)
	X(AST_EQX)
	X(AST_NEX)
	X(AST_GE)
	X(AST_GT)
	X(AST_ADD)
	X(AST_SUB)
	X(AST_MUL)
	X(AST_DIV)
	X(AST_MOD)
	X(AST_POW)
	X(AST_POS)
	X(AST_NEG)
	X(AST_LOGIC_AND)
	X(AST_LOGIC_OR)
	X(AST_LOGIC_NOT)
	X(AST_TERNARY)
	X(AST_MEMRD)
	X(AST_MEMWR)
	X(AST_MEMINIT)
	X(AST_TCALL)
	X(AST_ASSIGN)
	X(AST_CELL)
	X(AST_PRIMITIVE)
	X(AST_CELLARRAY)
	X(AST_ALWAYS)
	X(AST_INITIAL)
	X(AST_BLOCK)
	X(AST_ASSIGN_EQ)
	X(AST_ASSIGN_LE)
	X(AST_CASE)
	X(AST_COND)
	X(AST_CONDX)
	X(AST_CONDZ)
	X(AST_DEFAULT)
	X(AST_FOR)
	X(AST_WHILE)
	X(AST_REPEAT)
	X(AST_GENVAR)
	X(AST_GENFOR)
	X(AST_GENIF)
	X(AST_GENCASE)
	X(AST_GENBLOCK)
	X(AST_TECALL)
	X(AST_POSEDGE)
	X(AST_NEGEDGE)
	X(AST_EDGE)
	X(AST_INTERFACE)
	X(AST_INTERFACEPORT)
	X(AST_INTERFACEPORTTYPE)
	X(AST_MODPORT)
	X(AST_MODPORTMEMBER)
	X(AST_PACKAGE)
	X(AST_IMPORT)
	X(AST_WIRETYPE)
	X(AST_TYPEDEF)
	X(AST_STRUCT)
	X(AST_UNION)
	X(AST_STRUCT_ITEM)
	X(AST_SVA)
	X(AST_CLASS)
#undef X
	default:
		log_abort();
	}
}

// check if attribute exists and has non-zero value
bool AstNode::get_bool_attribute(RTLIL::IdString id)
{
	if (attributes.count(id) == 0)
		return false;

	auto& attr = attributes.at(id);
	if (attr->type != AST_CONSTANT)
		attr->input_error("Attribute `%s' with non-constant value!\n", id);

	return attr->integer != 0;
}

// create new node (AstNode constructor)
// (the optional child arguments make it easier to create AST trees)
AstNode::AstNode(AstSrcLocType loc, AstNodeType type, std::unique_ptr<AstNode> child1, std::unique_ptr<AstNode> child2, std::unique_ptr<AstNode> child3, std::unique_ptr<AstNode> child4)
{
	static unsigned int hashidx_count = 123456789;
	hashidx_count = mkhash_xorshift(hashidx_count);
	hashidx_ = hashidx_count;
	astnodes++;

	this->type = type;
	location = loc;
	is_input = false;
	is_output = false;
	is_reg = false;
	is_logic = false;
	is_signed = false;
	is_string = false;
	is_enum = false;
	is_wand = false;
	is_wor = false;
	is_unsized = false;
	was_checked = false;
	range_valid = false;
	range_swapped = false;
	is_custom_type = false;
	port_id = 0;
	range_left = -1;
	range_right = 0;
	unpacked_dimensions = 0;
	integer = 0;
	realvalue = 0;
	id2ast = NULL;
	basic_prep = false;
	lookahead = false;
	in_lvalue_from_above = false;
	in_param_from_above = false;
	in_lvalue = false;
	in_param = false;

	if (child1)
		children.push_back(std::move(child1));
	if (child2)
		children.push_back(std::move(child2));
	if (child3)
		children.push_back(std::move(child3));
	if (child4)
		children.push_back(std::move(child4));

	fixup_hierarchy_flags();
}

// rewrite id2ast back-pointers after a deep copy: pointers into the source
// subtree are rebound to the parallel node of the clone; pointers outside
// the source subtree are dropped (they would dangle once the source tree
// is destroyed). Used only where a clone outlives its source tree, e.g.
// package ASTs stored in design->verilog_packages.
static void rebase_id2ast(AstNode *n, std::unordered_map<const AstNode *, AstNode *> &clonemap)
{
	if (n->id2ast) {
		auto it = clonemap.find(n->id2ast);
		n->id2ast = it != clonemap.end() ? it->second : nullptr;
	}
	for (auto &c : n->children)
		if (c)
			rebase_id2ast(c.get(), clonemap);
}

// clone for retention beyond the source tree's lifetime (see rebase_id2ast)
std::unique_ptr<AstNode> AstNode::clone_rebased() const
{
	auto that = std::make_unique<AstNode>(this->location, this->type);
	std::unordered_map<const AstNode *, AstNode *> clonemap;
	cloneInto(*that.get(), &clonemap);
	rebase_id2ast(that.get(), clonemap);
	return that;
}

// create a (deep recursive) copy of a node
std::unique_ptr<AstNode> AstNode::clone() const
{
	auto that = std::make_unique<AstNode>(this->location, this->type);
	cloneInto(*that.get());
	return that;
}

// create a (deep recursive) copy of a node use 'other' as target root node
void AstNode::cloneInto(AstNode &other) const
{
	cloneInto(other, nullptr);
}

void AstNode::cloneInto(AstNode &other, std::unordered_map<const AstNode *, AstNode *> *clonemap) const
{
	if (clonemap)
		(*clonemap)[this] = &other;
	other.type = type;
	other.str = str;
	other.bits = bits;
	other.is_input = is_input;
	other.is_output = is_output;
	other.is_reg = is_reg;
	other.is_logic = is_logic;
	other.is_signed = is_signed;
	other.is_string = is_string;
	other.is_wand = is_wand;
	other.is_wor = is_wor;
	other.range_valid = range_valid;
	other.range_swapped = range_swapped;
	other.was_checked = was_checked;
	other.is_unsized = is_unsized;
	other.is_custom_type = is_custom_type;
	other.port_id = port_id,
	other.range_left = range_left,
	other.range_right = range_right;
	other.integer = integer;
	other.realvalue = realvalue;
	other.is_enum = is_enum;
	other.dimensions = dimensions;
	other.unpacked_dimensions = unpacked_dimensions;
	other.id2ast = id2ast;
	other.basic_prep = basic_prep;
	other.lookahead = lookahead;
	other.location = location;
	other.in_lvalue = in_lvalue;
	other.in_param = in_param;
	// Keep in_lvalue_from_above and in_param_from_above untouched

	// Assignment-pattern keys name the target's slot in its pattern, not
	// the value: a value rewritten in place (a struct member access, an
	// inlined function call) keeps its key unless the source has its own.
	std::vector<std::pair<RTLIL::IdString, std::unique_ptr<AstNode>>> pattern_keys;
	for (auto key : {ID(sv_member), ID(sv_typekey), ID(sv_index), ID(sv_strkey)})
		if (other.attributes.count(key) && !attributes.count(key))
			pattern_keys.emplace_back(key, std::move(other.attributes.at(key)));

	other.delete_children();
	if (clonemap) {
		for (auto& child : this->children) {
			auto cc = std::make_unique<AstNode>(child->location, child->type);
			child->cloneInto(*cc, clonemap);
			other.children.push_back(std::move(cc));
		}
	} else {
		for (auto& child : this->children)
			other.children.push_back(child->clone());
	}
	for (auto& [key, val] : this->attributes)
		other.attributes[key] = (val->clone());
	for (auto &[key, val] : pattern_keys)
		other.attributes[key] = std::move(val);
	 // fixup to set flags on cloned children
	other.fixup_hierarchy_flags();
}

// delete all children in this node
void AstNode::delete_children()
{
	children.clear();
	attributes.clear();
}

// AstNode destructor
AstNode::~AstNode()
{
	astnodes--;
	delete_children();
}

// create a nice text representation of the node
// (traverse tree by recursion, use 'other' pointer for diffing two AST trees)
void AstNode::dumpAst(FILE *f, std::string indent) const
{
	if (f == NULL) {
		logger().for_each_sink([&](LogSink &sink) {
			FILE *f = sink.file_handle();
			if (f)
				dumpAst(f, indent);
		});
		return;
	}

	std::string type_name = type2str(type);
	fprintf(f, "%s%s <%s>", indent.c_str(), type_name.c_str(), loc_string().c_str());

	if (!flag_no_dump_ptr) {
		if (id2ast)
			fprintf(f, " [%p -> %p]", this, id2ast);
		else
			fprintf(f, " [%p]", this);
	}

	if (!str.empty())
		fprintf(f, " str='%s'", str.c_str());
	if (!bits.empty()) {
		fprintf(f, " bits='");
		for (size_t i = bits.size(); i > 0; i--)
			fprintf(f, "%c", bits[i-1] == State::S0 ? '0' :
					bits[i-1] == State::S1 ? '1' :
					bits[i-1] == RTLIL::Sx ? 'x' :
					bits[i-1] == RTLIL::Sz ? 'z' : '?');
		fprintf(f, "'(%d)", GetSize(bits));
	}
	if (is_input)
		fprintf(f, " input");
	if (is_output)
		fprintf(f, " output");
	if (is_logic)
		fprintf(f, " logic");
	if (is_reg) // this is an AST dump, not Verilog - if we see "logic reg" that's fine.
		fprintf(f, " reg");
	if (is_signed)
		fprintf(f, " signed");
	if (is_unsized)
		fprintf(f, " unsized");
	if (basic_prep)
		fprintf(f, " basic_prep");
	if (lookahead)
		fprintf(f, " lookahead");
	if (port_id > 0)
		fprintf(f, " port=%d", port_id);
	if (range_valid || range_left != -1 || range_right != 0)
		fprintf(f, " %srange=[%d:%d]%s", range_swapped ? "swapped_" : "", range_left, range_right, range_valid ? "" : "!");
	if (integer != 0)
		fprintf(f, " int=%u", (int)integer);
	if (realvalue != 0)
		fprintf(f, " real=%e", realvalue);
	if (!dimensions.empty()) {
		fprintf(f, " dimensions=");
		for (auto &dim : dimensions) {
			int left = dim.range_right + dim.range_width - 1;
			int right = dim.range_right;
			if (dim.range_swapped)
				std::swap(left, right);
			fprintf(f, "[%d:%d]", left, right);
		}
	}
	if (is_enum) {
		fprintf(f, " type=enum");
	}
	if (in_lvalue)
		fprintf(f, " in_lvalue");
	if (in_param)
		fprintf(f, " in_param");
	fprintf(f, "\n");

	for (auto &it : attributes) {
		fprintf(f, "%s  ATTR %s:\n", indent.c_str(), it.first.c_str());
		it.second->dumpAst(f, indent + "    ");
	}

	for (size_t i = 0; i < children.size(); i++)
		children[i]->dumpAst(f, indent + "  ");

	fflush(f);
}

// helper function for AstNode::dumpVlog()
static std::string id2vl(std::string txt)
{
	if (txt.size() > 1 && txt[0] == '\\')
		txt = txt.substr(1);
	for (size_t i = 0; i < txt.size(); i++) {
		if ('A' <= txt[i] && txt[i] <= 'Z') continue;
		if ('a' <= txt[i] && txt[i] <= 'z') continue;
		if ('0' <= txt[i] && txt[i] <= '9') continue;
		if (txt[i] == '_') continue;
		txt = "\\" + txt + " ";
		break;
	}
	return txt;
}

// dump AST node as Verilog pseudo-code
void AstNode::dumpVlog(FILE *f, std::string indent) const
{
	bool first = true;
	std::string txt;
	std::vector<AstNode*> rem_children1, rem_children2;

	if (f == NULL) {
		logger().for_each_sink([&](LogSink &sink) {
			FILE *f = sink.file_handle();
			if (f)
				dumpVlog(f, indent);
		});
		return;
	}

	for (auto &it : attributes) {
		fprintf(f, "%s" "(* %s = ", indent.c_str(), id2vl(it.first.str()).c_str());
		it.second->dumpVlog(f, "");
		fprintf(f, " *)%s", indent.empty() ? "" : "\n");
	}

	switch (type)
	{
	case AST_MODULE:
		fprintf(f, "%s" "module %s(", indent.c_str(), id2vl(str).c_str());
		for (const auto& child : children)
			if (child->type == AST_WIRE && (child->is_input || child->is_output)) {
				fprintf(f, "%s%s", first ? "" : ", ", id2vl(child->str).c_str());
				first = false;
			}
		fprintf(f, ");\n");

		for (const auto& child : children)
			if (child->type == AST_PARAMETER || child->type == AST_LOCALPARAM || child->type == AST_DEFPARAM)
				child->dumpVlog(f, indent + "  ");
			else
				rem_children1.push_back(child.get());

		for (auto child : rem_children1)
			if (child->type == AST_WIRE || child->type == AST_AUTOWIRE || child->type == AST_MEMORY)
				child->dumpVlog(f, indent + "  ");
			else
				rem_children2.push_back(child);
		rem_children1.clear();

		for (auto child : rem_children2)
			if (child->type == AST_TASK || child->type == AST_FUNCTION)
				child->dumpVlog(f, indent + "  ");
			else
				rem_children1.push_back(child);
		rem_children2.clear();

		for (auto child : rem_children1)
			child->dumpVlog(f, indent + "  ");
		rem_children1.clear();

		fprintf(f, "%s" "endmodule\n", indent.c_str());
		break;

	case AST_WIRE:
		if (is_input && is_output)
			fprintf(f, "%s" "inout", indent.c_str());
		else if (is_input)
			fprintf(f, "%s" "input", indent.c_str());
		else if (is_output)
			fprintf(f, "%s" "output", indent.c_str());
		else if (!is_reg)
			fprintf(f, "%s" "wire", indent.c_str());
		if (is_reg)
			fprintf(f, "%s" "reg", (is_input || is_output) ? " " : indent.c_str());
		if (is_signed)
			fprintf(f, " signed");
		for (const auto& child : children) {
			fprintf(f, " ");
			child->dumpVlog(f, "");
		}
		fprintf(f, " %s", id2vl(str).c_str());
		fprintf(f, ";\n");
		break;

	case AST_WIRETYPE:
		fprintf(f, "%s", id2vl(str).c_str());
		break;

	case AST_MEMORY:
		fprintf(f, "%s" "memory", indent.c_str());
		if (is_signed)
			fprintf(f, " signed");
		for (const auto& child : children) {
			fprintf(f, " ");
			child->dumpVlog(f, "");
			if (first)
				fprintf(f, " %s", id2vl(str).c_str());
			first = false;
		}
		fprintf(f, ";\n");
		break;

	if (0) { case AST_MEMRD:   txt = "@memrd@";  }
	if (0) { case AST_MEMINIT: txt = "@meminit@";  }
	if (0) { case AST_MEMWR:   txt = "@memwr@";  }
		fprintf(f, "%s%s", indent.c_str(), txt.c_str());
		for (const auto& child : children) {
			fprintf(f, first ? "(" : ", ");
			child->dumpVlog(f, "");
			first = false;
		}
		fprintf(f, ")");
		if (type != AST_MEMRD)
			fprintf(f, ";\n");
		break;

	case AST_RANGE:
		if (range_valid) {
			if (range_swapped)
				fprintf(f, "[%d:%d]", range_right, range_left);
			else
				fprintf(f, "[%d:%d]", range_left, range_right);
		} else {
			for (const auto& child : children) {
				fprintf(f, "%c", first ? '[' : ':');
				child->dumpVlog(f, "");
				first = false;
			}
			fprintf(f, "]");
		}
		break;

	case AST_MULTIRANGE:
		for (const auto& child : children)
			child->dumpVlog(f, "");
		break;

	case AST_ALWAYS:
		fprintf(f, "%s" "always @", indent.c_str());
		for (const auto& child : children) {
			if (child->type != AST_POSEDGE && child->type != AST_NEGEDGE && child->type != AST_EDGE)
				continue;
			fprintf(f, first ? "(" : ", ");
			child->dumpVlog(f, "");
			first = false;
		}
		fprintf(f, first ? "*\n" : ")\n");
		for (const auto& child : children) {
			if (child->type != AST_POSEDGE && child->type != AST_NEGEDGE && child->type != AST_EDGE)
				child->dumpVlog(f, indent + "  ");
		}
		break;

	case AST_INITIAL:
		fprintf(f, "%s" "initial\n", indent.c_str());
		for (const auto& child : children) {
			if (child->type != AST_POSEDGE && child->type != AST_NEGEDGE && child->type != AST_EDGE)
				child->dumpVlog(f, indent + "  ");
		}
		break;

	case AST_POSEDGE:
	case AST_NEGEDGE:
	case AST_EDGE:
		if (type == AST_POSEDGE)
			fprintf(f, "posedge ");
		if (type == AST_NEGEDGE)
			fprintf(f, "negedge ");
		for (const auto& child : children)
			child->dumpVlog(f, "");
		break;

	case AST_IDENTIFIER:
		{
			AstNode *member_node = get_struct_member();
			if (member_node)
				fprintf(f, "%s[%d:%d]", id2vl(str).c_str(), member_node->range_left, member_node->range_right);
			else
				fprintf(f, "%s", id2vl(str).c_str());
		}
		for (const auto& child : children)
			child->dumpVlog(f, "");
		break;

	case AST_STRUCT:
	case AST_UNION:
	case AST_STRUCT_ITEM:
		fprintf(f, "%s", id2vl(str).c_str());
		break;

	case AST_CONSTANT:
		if (!str.empty())
			fprintf(f, "\"%s\"", str.c_str());
		else if (bits.size() == 32)
			fprintf(f, "%d", RTLIL::Const(bits).as_int());
		else
			fprintf(f, "%d'b %s", GetSize(bits), RTLIL::Const(bits).as_string().c_str());
		break;

	case AST_REALVALUE:
		fprintf(f, "%e", realvalue);
		break;

	case AST_BLOCK:
		if (children.size() == 1) {
			children[0]->dumpVlog(f, indent);
		} else {
			fprintf(f, "%s" "begin\n", indent.c_str());
			for (const auto& child : children)
				child->dumpVlog(f, indent + "  ");
			fprintf(f, "%s" "end\n", indent.c_str());
		}
		break;

	case AST_CASE:
		if (children.size() > 1 && children[1]->type == AST_CONDX)
			fprintf(f, "%s" "casex (", indent.c_str());
		else if (children.size() > 1 && children[1]->type == AST_CONDZ)
			fprintf(f, "%s" "casez (", indent.c_str());
		else
			fprintf(f, "%s" "case (", indent.c_str());
		children[0]->dumpVlog(f, "");
		fprintf(f, ")\n");
		for (size_t i = 1; i < children.size(); i++) {
			const auto& child = children[i];
			child->dumpVlog(f, indent + "  ");
		}
		fprintf(f, "%s" "endcase\n", indent.c_str());
		break;

	case AST_COND:
	case AST_CONDX:
	case AST_CONDZ:
		for (const auto& child : children) {
			if (child->type == AST_BLOCK) {
				fprintf(f, ":\n");
				child->dumpVlog(f, indent + "  ");
				first = true;
			} else {
				fprintf(f, "%s", first ? indent.c_str() : ", ");
				if (child->type == AST_DEFAULT)
					fprintf(f, "default");
				else
					child->dumpVlog(f, "");
				first = false;
			}
		}
		break;

	case AST_ASSIGN:
		fprintf(f, "%sassign ", indent.c_str());
		children[0]->dumpVlog(f, "");
		fprintf(f, " = ");
		children[1]->dumpVlog(f, "");
		fprintf(f, ";\n");
		break;

	case AST_ASSIGN_EQ:
	case AST_ASSIGN_LE:
		fprintf(f, "%s", indent.c_str());
		children[0]->dumpVlog(f, "");
		fprintf(f, " %s ", type == AST_ASSIGN_EQ ? "=" : "<=");
		children[1]->dumpVlog(f, "");
		fprintf(f, ";\n");
		break;

	case AST_CONCAT:
		fprintf(f, "{");
		for (int i = GetSize(children)-1; i >= 0; i--) {
			const auto& child = children[i];
			if (!first)
				fprintf(f, ", ");
			child->dumpVlog(f, "");
			first = false;
		}
		fprintf(f, "}");
		break;

	case AST_REPLICATE:
		fprintf(f, "{");
		children[0]->dumpVlog(f, "");
		fprintf(f, "{");
		children[1]->dumpVlog(f, "");
		fprintf(f, "}}");
		break;

	case AST_ASSIGN_PATTERN:
		fprintf(f, "'{");
		for (int i = 0; i < GetSize(children); i++) {
			if (i != 0)
				fprintf(f, ", ");
			children[i]->dumpVlog(f, "");
		}
		fprintf(f, "}");
		break;

	if (0) { case AST_BIT_NOT:     txt = "~";  }
	if (0) { case AST_REDUCE_AND:  txt = "&";  }
	if (0) { case AST_REDUCE_OR:   txt = "|";  }
	if (0) { case AST_REDUCE_XOR:  txt = "^";  }
	if (0) { case AST_REDUCE_XNOR: txt = "~^"; }
	if (0) { case AST_REDUCE_BOOL: txt = "|";  }
	if (0) { case AST_POS:         txt = "+";  }
	if (0) { case AST_NEG:         txt = "-";  }
	if (0) { case AST_LOGIC_NOT:   txt = "!";  }
	if (0) { case AST_SELFSZ:      txt = "@selfsz@";  }
	if (0) { case AST_TO_SIGNED:   txt = "signed'";  }
	if (0) { case AST_TO_UNSIGNED: txt = "unsigned'";  }
		fprintf(f, "%s(", txt.c_str());
		children[0]->dumpVlog(f, "");
		fprintf(f, ")");
		break;

	case AST_CAST_SIZE:
		switch (children[0]->type)
		{
		case AST_WIRE:
			if (children[0]->children.size() > 0)
				children[0]->children[0]->dumpVlog(f, "");
			else
				fprintf(f, "%d'", children[0]->range_left - children[0]->range_right + 1);
			break;
		default:
			children[0]->dumpVlog(f, "");
		}
		fprintf(f, "'(");
		children[1]->dumpVlog(f, "");
		fprintf(f, ")");
		break;

	if (0) { case AST_BIT_AND:      txt = "&";   }
	if (0) { case AST_BIT_OR:       txt = "|";   }
	if (0) { case AST_BIT_XOR:      txt = "^";   }
	if (0) { case AST_BIT_XNOR:     txt = "~^";  }
	if (0) { case AST_SHIFT_LEFT:   txt = "<<";  }
	if (0) { case AST_SHIFT_RIGHT:  txt = ">>";  }
	if (0) { case AST_SHIFT_SLEFT:  txt = "<<<"; }
	if (0) { case AST_SHIFT_SRIGHT: txt = ">>>"; }
	if (0) { case AST_SHIFTX:       txt = "@shiftx@"; }
	if (0) { case AST_SHIFT:        txt = "@shift@"; }
	if (0) { case AST_LT:           txt = "<";   }
	if (0) { case AST_LE:           txt = "<=";  }
	if (0) { case AST_EQ:           txt = "==";  }
	if (0) { case AST_NE:           txt = "!=";  }
	if (0) { case AST_EQX:          txt = "===";  }
	if (0) { case AST_NEX:          txt = "!==";  }
	if (0) { case AST_GE:           txt = ">=";  }
	if (0) { case AST_GT:           txt = ">";   }
	if (0) { case AST_ADD:          txt = "+";   }
	if (0) { case AST_SUB:          txt = "-";   }
	if (0) { case AST_MUL:          txt = "*";   }
	if (0) { case AST_DIV:          txt = "/";   }
	if (0) { case AST_MOD:          txt = "%";   }
	if (0) { case AST_POW:          txt = "**";  }
	if (0) { case AST_LOGIC_AND:    txt = "&&";  }
	if (0) { case AST_LOGIC_OR:     txt = "||";  }
		fprintf(f, "(");
		children[0]->dumpVlog(f, "");
		fprintf(f, ")%s(", txt.c_str());
		children[1]->dumpVlog(f, "");
		fprintf(f, ")");
		break;

	case AST_TERNARY:
		fprintf(f, "(");
		children[0]->dumpVlog(f, "");
		fprintf(f, ") ? (");
		children[1]->dumpVlog(f, "");
		fprintf(f, ") : (");
		children[2]->dumpVlog(f, "");
		fprintf(f, ")");
		break;

	default:
		std::string type_name = type2str(type);
		fprintf(f, "%s" "/** %s **/%s", indent.c_str(), type_name.c_str(), indent.empty() ? "" : "\n");
		// dumpAst(f, indent, NULL);
	}

	fflush(f);
}

// check if two AST nodes are identical
bool AstNode::operator==(const AstNode &other) const
{
	if (type != other.type)
		return false;
	if (children.size() != other.children.size())
		return false;
	if (str != other.str)
		return false;
	if (bits != other.bits)
		return false;
	if (is_input != other.is_input)
		return false;
	if (is_output != other.is_output)
		return false;
	if (is_logic != other.is_logic)
		return false;
	if (is_reg != other.is_reg)
		return false;
	if (is_signed != other.is_signed)
		return false;
	if (is_string != other.is_string)
		return false;
	if (range_valid != other.range_valid)
		return false;
	if (range_swapped != other.range_swapped)
		return false;
	if (port_id != other.port_id)
		return false;
	if (range_left != other.range_left)
		return false;
	if (range_right != other.range_right)
		return false;
	if (integer != other.integer)
		return false;
	for (size_t i = 0; i < children.size(); i++)
		if (*children[i] != *other.children[i])
			return false;
	return true;
}

// check if two AST nodes are not identical
bool AstNode::operator!=(const AstNode &other) const
{
	return !(*this == other);
}

// check if this AST contains the given node
bool AstNode::contains(const AstNode *other) const
{
	if (this == other)
		return true;
	for (const auto& child : children)
		if (child->contains(other))
			return true;
	return false;
}

// create an AST node for a constant (using a 32 bit int as value)
std::unique_ptr<AstNode> AstNode::mkconst_int(AstSrcLocType loc, uint32_t v, bool is_signed, int width)
{
	auto node = std::make_unique<AstNode>(loc, AST_CONSTANT);
	node->integer = v;
	node->is_signed = is_signed;
	for (int i = 0; i < width; i++) {
		node->bits.push_back((v & 1) ? State::S1 : State::S0);
		v = v >> 1;
	}
	node->range_valid = true;
	node->range_left = width-1;
	node->range_right = 0;
	return node;
}

// create an AST node for a constant (using a bit vector as value)
std::unique_ptr<AstNode> AstNode::mkconst_bits(AstSrcLocType loc, const std::vector<RTLIL::State> &v, bool is_signed, bool is_unsized)
{
	auto node = std::make_unique<AstNode>(loc, AST_CONSTANT);
	node->is_signed = is_signed;
	node->bits = v;
	for (size_t i = 0; i < 32; i++) {
		if (i < node->bits.size())
			node->integer |= (node->bits[i] == State::S1) << i;
		else if (is_signed && !node->bits.empty())
			node->integer |= (node->bits.back() == State::S1) << i;
	}
	node->range_valid = true;
	node->range_left = node->bits.size()-1;
	node->range_right = 0;
	node->is_unsized = is_unsized;
	return node;
}

std::unique_ptr<AstNode> AstNode::mkconst_bits(AstSrcLocType loc, const std::vector<RTLIL::State> &v, bool is_signed)
{
	return mkconst_bits(loc, v, is_signed, false);
}

// create an AST node for a constant (using a string in bit vector form as value)
std::unique_ptr<AstNode> AstNode::mkconst_str(AstSrcLocType loc, const std::vector<RTLIL::State> &v)
{
	auto node = mkconst_str(loc, RTLIL::Const(v).decode_string());
	node->bits = v;
	return node;
}

// create an AST node for a constant (using a string as value)
std::unique_ptr<AstNode> AstNode::mkconst_str(AstSrcLocType loc, const std::string &str)
{
	std::unique_ptr<AstNode> node;

	// LRM 1364-2005 5.2.3.3 The empty string literal ("") shall be considered
	// equivalent to the ASCII NUL ("\0")
	if (str.empty()) {
		node = AstNode::mkconst_int(loc, 0, false, 8);
	} else {
		std::vector<RTLIL::State> data;
		data.reserve(str.size() * 8);
		for (size_t i = 0; i < str.size(); i++) {
			unsigned char ch = str[str.size() - i - 1];
			for (int j = 0; j < 8; j++) {
				data.push_back((ch & 1) ? State::S1 : State::S0);
				ch = ch >> 1;
			}
		}
		node = AstNode::mkconst_bits(loc, data, false);
	}

	node->is_string = true;
	node->str = str;
	return node;
}

// create a temporary register
std::unique_ptr<AstNode> AstNode::mktemp_logic(AstSrcLocType loc, const std::string &name, AstNode *mod, bool nosync, int range_left, int range_right, bool is_signed)
{
	auto wire_owned = std::make_unique<AstNode>(loc, AST_WIRE, std::make_unique<AstNode>(loc, AST_RANGE, mkconst_int(loc, range_left, true), mkconst_int(loc, range_right, true)));
	auto* wire = wire_owned.get();
	wire->str = stringf("%s%s:%d$%d", name, RTLIL::encode_filename(*location.begin.filename), location.begin.line, autoidx++);
	if (nosync)
		wire->set_attribute(ID::nosync, AstNode::mkconst_int(loc, 1, false));
	wire->is_signed = is_signed;
	wire->is_logic = true;
	mod->children.push_back(std::move(wire_owned));
	while (wire->simplify(true, 1, -1, false)) { }

	auto ident = std::make_unique<AstNode>(loc, AST_IDENTIFIER);
	ident->str = wire->str;
	ident->id2ast = wire;

	return ident;
}

bool AstNode::bits_only_01() const
{
	for (auto bit : bits)
		if (bit != State::S0 && bit != State::S1)
			return false;
	return true;
}

RTLIL::Const AstNode::bitsAsUnsizedConst(int width)
{
	RTLIL::State extbit = bits.back();
	while (width > GetSize(bits))
		bits.push_back(extbit);
	return RTLIL::Const(bits);
}

RTLIL::Const AstNode::bitsAsConst(int width, bool is_signed)
{
	std::vector<RTLIL::State> bits = this->bits;
	if (width >= 0 && width < GetSize(bits))
		bits.resize(width);
	if (width >= 0 && width > GetSize(bits)) {
		RTLIL::State extbit = RTLIL::State::S0;
		if ((is_signed || is_unsized) && !bits.empty())
			extbit = bits.back();
		while (width > GetSize(bits))
			bits.push_back(extbit);
	}
	return RTLIL::Const(bits);
}

RTLIL::Const AstNode::bitsAsConst(int width)
{
	return bitsAsConst(width, is_signed);
}

RTLIL::Const AstNode::asAttrConst() const
{
	log_assert(type == AST_CONSTANT);

	return is_string ? RTLIL::Const(str) : RTLIL::Const(bits);
}

RTLIL::Const AstNode::asParaConst() const
{
	if (type == AST_REALVALUE)
	{
		auto strnode = AstNode::mkconst_str(location, stringf("%f", realvalue));
		RTLIL::Const val = strnode->asAttrConst();
		val.flags |= RTLIL::CONST_FLAG_REAL;
		return val;
	}

	RTLIL::Const val = asAttrConst();
	if (is_signed)
		val.flags |= RTLIL::CONST_FLAG_SIGNED;
	if (is_unsized)
		val.flags |= RTLIL::CONST_FLAG_UNSIZED;
	return val;
}

bool AstNode::asBool() const
{
	log_assert(type == AST_CONSTANT);
	for (auto &bit : bits)
		if (bit == RTLIL::State::S1)
			return true;
	return false;
}

int AstNode::isConst() const
{
	if (type == AST_CONSTANT)
		return 1;
	if (type == AST_REALVALUE)
		return 2;
	return 0;
}

uint64_t AstNode::asInt(bool is_signed)
{
	if (type == AST_CONSTANT)
	{
		RTLIL::Const v = bitsAsConst(64, is_signed);
		uint64_t ret = 0;

		for (int i = 0; i < 64; i++)
			if (v.at(i) == RTLIL::State::S1)
				ret |= uint64_t(1) << i;

		return ret;
	}

	if (type == AST_REALVALUE)
		return uint64_t(realvalue);

	degrade(location.to_loc(), "Non-constant value of type %s used as an integer; using 0.\n", type2str(type).c_str());
	return 0;
}

double AstNode::asReal(bool is_signed)
{
	if (type == AST_CONSTANT)
	{
		RTLIL::Const val(bits);

		bool is_negative = is_signed && !val.empty() && val.back() == RTLIL::State::S1;
		if (is_negative)
			val = const_neg(val, val, false, false, val.size());

		double v = 0;
		for (auto i = 0; i < val.size(); i++)
			// IEEE Std 1800-2012 Par 6.12.2: Individual bits that are x or z in
			// the net or the variable shall be treated as zero upon conversion.
			if (val.at(i) == RTLIL::State::S1)
				v += exp2(i);
		if (is_negative)
			v *= -1;

		return v;
	}

	if (type == AST_REALVALUE)
		return realvalue;

	log_abort();
}

RTLIL::Const AstNode::realAsConst(int width)
{
	// IEEE 1800-2017 6.12.2: real numbers are converted to integers by
	// ROUNDING to the nearest integer (ties away from zero), not by
	// truncation; only $rtoi truncates.  (A previous fork revision
	// truncated here, which upstream tests/simple/realexpr.v catches:
	// 123.45 + 0.2 -> 124, not 123.)
	double v = round(realvalue);
	RTLIL::Const result;
	if (!std::isfinite(v)) {
		result = std::vector<RTLIL::State>(width, RTLIL::State::Sx);
	} else {
		bool is_negative = v < 0;
		if (is_negative)
			v *= -1;
		RTLIL::Const::Builder b(width);
		for (int i = 0; i < width; i++, v /= 2)
			b.push_back((fmod(floor(v), 2) != 0) ? RTLIL::State::S1 : RTLIL::State::S0);
		result = b.build();
		if (is_negative)
			result = const_neg(result, result, false, false, result.size());
	}
	return result;
}

std::string AstNode::loc_string() const
{
	return stringf("%s:%d.%d-%d.%d", location.begin.filename->c_str(), location.begin.line, location.begin.column, location.end.line, location.end.column);
}

void AST::set_src_attr(RTLIL::AttrObject *obj, const AstNode *ast)
{
	obj->attributes[ID::src] = ast->loc_string();
}

static bool param_has_no_default(const AstNode* param) {
	const auto &children = param->children;
	log_assert(param->type == AST_PARAMETER);
	// Children are the default value slot followed by an optional wiretype
	// and an optional packed range from the declared type.
	log_assert(children.size() <= 3);
	// A typed one keeps a placeholder value marked sv_no_default (the
	// parser); an override replaces it.
	return children.empty() ||
		(children.size() == 1 && children[0]->type == AST_RANGE) ||
		children[0]->attributes.count(ID(sv_no_default));
}

static RTLIL::Module *process_module(RTLIL::Design *design, AstNode *ast, bool defer, std::unique_ptr<AstNode> original_ast = NULL, bool quiet = false)
{
	// The read mode travels with the module AST: a module read with
	// `-permissive` is derived ($paramod) long after its read_verilog, by
	// the hierarchy pass, possibly after a strict read reset the global.
	// AST::process tags the module node; restore the flag for the
	// duration of this elaboration.
	struct ModeGuard {
		bool saved;
		ModeGuard(bool v) : saved(flag_permissive) { if (v) flag_permissive = true; }
		~ModeGuard() { flag_permissive = saved; }
	} mode_guard(ast->attributes.count(IdString("\\sv_permissive")) > 0);
	log_assert(current_scope.empty());
	log_assert(ast->type == AST_MODULE || ast->type == AST_INTERFACE);

	// fe206: a strict parse-time refusal recorded in the module (see
	// parse_degrade) is raised now that the module is elaborated
	if (!defer) {
		auto it = ast->attributes.find(ID(sv_pending_refusal));
		if (it != ast->attributes.end() && it->second) {
			std::string first = it->second->str;
			size_t rs = first.find('\x1e');
			if (rs != std::string::npos)
				first = first.substr(0, rs);
			size_t a = first.find('\x1f'), b = a == std::string::npos ? a : first.find('\x1f', a + 1);
			if (b != std::string::npos)
				degrade_impl(LogSourceLocation(first.substr(0, a), atoi(first.substr(a + 1, b - a - 1).c_str())), first.substr(b + 1));
			ast->attributes.erase(it);
		}
	}

	if (defer)
		log("Storing AST representation for module `%s'.\n", ast->str);
	else if (!quiet) {
		log("Generating RTLIL representation for module `%s'.\n", ast->str);
	}

	AstModule *module = new AstModule;
	current_module = module;

	module->ast = nullptr;
	module->name = ast->str;
	set_src_attr(module, ast);
	module->set_bool_attribute(ID::cells_not_processed);
	// record the read mode in the design: passes that have their own
	// upstream-error / fork-leniency split (proc_dlatch's always_comb
	// latch) key on it, and provers can refuse permissive designs
	if (flag_permissive)
		module->set_bool_attribute(IdString("\\sv_permissive"));

	current_ast_mod = ast;
	std::unique_ptr<AstNode> ast_before_simplify;
	if (original_ast != NULL)
		ast_before_simplify = std::move(original_ast);
	else
		ast_before_simplify = ast->clone();

	if (flag_dump_ast1) {
		log("Dumping AST before simplification:\n");
		ast->dumpAst(NULL, "    ");
		log("--- END OF AST DUMP ---\n");
	}
	if (flag_dump_vlog1) {
		log("Dumping Verilog AST before simplification:\n");
		ast->dumpVlog(NULL, "    ");
		log("--- END OF AST DUMP ---\n");
	}

	if (!defer)
	{
		for (auto& node : ast->children)
			if (node->type == AST_PARAMETER && param_has_no_default(node.get()))
				node->input_error("Parameter `%s' has no default value and has not been overridden!\n", node->str);

		bool blackbox_module = flag_lib;

		// An INTERFACE whose body is only its port list (`interface
		// if(output bit [7:0] p); endinterface`) is a signal bundle, not a
		// blackbox stub: boxing it made hierarchy skip the instance, so a
		// parent's `ip.p` never became the interface's 8-bit signal and
		// stayed a 1-bit implicit net (a silent wrong value; sv-tests
		// 16.10 *-uvm, register v3 C1).  Interfaces are never auto-boxed.
		if (!blackbox_module && !flag_noblackbox && ast->type != AST_INTERFACE) {
			// A portless empty module is useless as a blackbox stub and
			// would be excluded from the default design selection (boxed
			// modules), so only portless-free logic below applies.
			bool has_ports = false;
			for (const auto& child : ast->children)
				if (child->type == AST_WIRE && (child->is_input || child->is_output)) {
					has_ports = true;
					break;
				}
			blackbox_module = true;
			for (const auto& child : ast->children) {
				if (child->type == AST_WIRE && (child->is_input || child->is_output))
					continue;
				if (child->type == AST_PARAMETER || child->type == AST_LOCALPARAM)
					continue;
				if (child->type == AST_CELL && child->children.size() > 0 && child->children[0]->type == AST_CELLTYPE &&
						(child->children[0]->str == "$specify2" || child->children[0]->str == "$specify3" || child->children[0]->str == "$specrule"))
					continue;
				blackbox_module = false;
				break;
			}
			if (blackbox_module && !has_ports)
				blackbox_module = false;
		}

		// simplify this module or interface using the current design as context
		// for lookup up ports and wires within cells
		set_simplify_design_context(design);
		while (ast->simplify(!flag_noopt, 0, -1, false)) { }
		set_simplify_design_context(nullptr);

		if (flag_dump_ast2) {
			log("Dumping AST after simplification:\n");
			ast->dumpAst(NULL, "    ");
			log("--- END OF AST DUMP ---\n");
		}

		if (flag_dump_vlog2) {
			log("Dumping Verilog AST after simplification:\n");
			ast->dumpVlog(NULL, "    ");
			log("--- END OF AST DUMP ---\n");
		}
		for (auto &attr: ast->attributes)
			log_assert((bool)attr.second.get());
		if (flag_nowb && ast->attributes.count(ID::whitebox)) {
			ast->attributes.erase(ID::whitebox);
		}
		for (auto &attr: ast->attributes)
			log_assert((bool)attr.second.get());
		if (ast->attributes.count(ID::lib_whitebox)) {
			if (flag_lib && !flag_nowb) {
				ast->attributes[ID::whitebox] = std::move(
					ast->attributes[ID::lib_whitebox]
				);
			}
			ast->attributes.erase(ID::lib_whitebox);
		}
		for (auto &attr: ast->attributes)
			log_assert((bool)attr.second.get());

		if (!blackbox_module && ast->attributes.count(ID::blackbox)) {
			auto& n = ast->attributes.at(ID::blackbox);
			if (n->type != AST_CONSTANT)
				ast->input_error("Got blackbox attribute with non-constant value!\n");
			blackbox_module = n->asBool();
		}

		if (blackbox_module && ast->attributes.count(ID::whitebox)) {
			auto& n = ast->attributes.at(ID::whitebox);
			if (n->type != AST_CONSTANT)
				ast->input_error("Got whitebox attribute with non-constant value!\n");
			blackbox_module = !n->asBool();
		}

		if (ast->attributes.count(ID::noblackbox)) {
			if (blackbox_module) {
				auto& n = ast->attributes.at(ID::noblackbox);
				if (n->type != AST_CONSTANT)
					ast->input_error("Got noblackbox attribute with non-constant value!\n");
				blackbox_module = !n->asBool();
			}
			ast->attributes.erase(ID::noblackbox);
		}
		for (auto &attr: ast->attributes)
			log_assert((bool)attr.second.get());
		if (blackbox_module)
		{
			if (ast->attributes.count(ID::whitebox)) {
				ast->attributes.erase(ID::whitebox);
			}

			if (ast->attributes.count(ID::lib_whitebox)) {
				ast->attributes.erase(ID::lib_whitebox);
			}

			std::vector<std::unique_ptr<AstNode>> new_children;
			for (auto& child : ast->children) {
				if (child->type == AST_WIRE && (child->is_input || child->is_output)) {
					new_children.push_back(std::move(child));
				} else if (child->type == AST_PARAMETER) {
					new_children.push_back(std::move(child));
				} else if (child->type == AST_CELL && child->children.size() > 0 && child->children[0]->type == AST_CELLTYPE &&
						(child->children[0]->str == "$specify2" || child->children[0]->str == "$specify3" || child->children[0]->str == "$specrule")) {
					new_children.push_back(std::move(child));
				}
			}

			ast->children.swap(new_children);

			if (ast->attributes.count(ID::blackbox) == 0) {
				ast->set_attribute(ID::blackbox, AstNode::mkconst_int(ast->location, 1, false));
			}
		}

		ignoreThisSignalsInInitial = RTLIL::SigSpec();
		init_order_end();

		for (auto &attr : ast->attributes) {
			log_assert((bool)attr.second.get());
			if (attr.second->type != AST_CONSTANT)
				ast->input_error("Attribute `%s' with non-constant value!\n", attr.first);
			module->attributes[attr.first] = attr.second->asAttrConst();
		}
		for (size_t i = 0; i < ast->children.size(); i++) {
			const auto& node = ast->children[i];
			if (node->type == AST_WIRE || node->type == AST_MEMORY)
				node->genRTLIL();
		}
		for (size_t i = 0; i < ast->children.size(); i++) {
			const auto& node = ast->children[i];
			if (node->type != AST_WIRE && node->type != AST_MEMORY && node->type != AST_INITIAL)
				node->genRTLIL();
		}

		ignoreThisSignalsInInitial.sort_and_unify();

		// declaration initializers run before every initial block (IEEE
		// 1800-2017 6.8)
		init_order_begin(ast);
		for (bool decl_init : {true, false})
			for (size_t i = 0; i < ast->children.size(); i++) {
				const auto& node = ast->children[i];
				if (node->type == AST_INITIAL && node->get_bool_attribute(ID(sv_decl_init)) == decl_init)
					node->genRTLIL();
			}
		init_order_end();

		ignoreThisSignalsInInitial = RTLIL::SigSpec();
		current_scope.clear();
	}
	else {
		for (auto &attr : ast->attributes) {
			if (attr.second->type != AST_CONSTANT)
				continue;
			module->attributes[attr.first] = attr.second->asAttrConst();
		}
		for (const auto& node : ast->children)
			if (node->type == AST_PARAMETER ||
					(node->type == AST_TYPEDEF && node->attributes.count(ID(type_param))))
				current_module->avail_parameters(node->str);
	}

	if (ast->type == AST_INTERFACE)
		module->set_bool_attribute(ID::is_interface);
	if (!defer)
		for (const auto &node : ast->children)
			if ((node->type == AST_PARAMETER || node->type == AST_LOCALPARAM) && !node->children.empty() &&
					node->children[0]->type == AST_CONSTANT)
				module->folded_params[node->str] = node->children[0]->clone();
	if (!defer) {
		std::function<void(AstNode*, const std::string&, std::vector<std::tuple<std::string, int, int, bool>>&)> members =
				[&](AstNode *snode, const std::string &prefix, std::vector<std::tuple<std::string, int, int, bool>> &out) {
			for (auto &m : snode->children) {
				if (!m || m->str.empty())
					continue;
				std::string mname = prefix + m->str;
				if (m->type == AST_STRUCT || m->type == AST_UNION) {
					int lo = INT_MAX, hi = INT_MIN;
					std::vector<std::tuple<std::string, int, int, bool>> sub;
					members(m.get(), mname + ".", sub);
					for (auto &e : sub) {
						lo = std::min(lo, std::get<1>(e));
						hi = std::max(hi, std::get<1>(e) + std::get<2>(e) - 1);
					}
					if (lo <= hi)
						out.emplace_back(mname, lo, hi - lo + 1, false);
					out.insert(out.end(), sub.begin(), sub.end());
				} else if (m->type == AST_STRUCT_ITEM && m->range_valid && m->range_left >= m->range_right) {
					out.emplace_back(mname, m->range_right, m->range_left - m->range_right + 1, m->is_signed);
				}
			}
		};
		// the struct behind a wire: its wiretype attribute holds the struct
		// itself or a typedef's name (the module's own typedefs and type
		// parameters, then the design's and its packages')
		std::function<AstNode*(AstNode*, int)> struct_of = [&](AstNode *decl, int depth) -> AstNode* {
			if (depth > 8 || !decl->attributes.count(ID::wiretype))
				return nullptr;
			AstNode *wt = decl->attributes.at(ID::wiretype).get();
			if (wt->type == AST_STRUCT || wt->type == AST_UNION)
				return wt;
			if (wt->type != AST_CONSTANT)
				return nullptr;
			AstNode *td = nullptr;
			for (auto &n : ast->children)
				if (n && n->type == AST_TYPEDEF && n->str == wt->str)
					td = n.get();
			// a package's typedef (this read's packages, or earlier
			// reads' in the design): `pk::t' or `t' itself, or an
			// unqualified `t' (an import) that exactly one package defines
			auto short_name = [](const std::string &n) {
				size_t p = n.rfind("::");
				return p == std::string::npos ? n : "\\" + n.substr(p + 2);
			};
			std::vector<AstNode*> pkgs, globals;
			if (current_ast)
				for (auto &n : current_ast->children)
					if (n && n->type == AST_PACKAGE)
						pkgs.push_back(n.get());
					else if (n)
						globals.push_back(n.get());
			for (auto &n : design->verilog_packages)
				pkgs.push_back(n.get());
			for (auto &n : design->verilog_globals)
				globals.push_back(n.get());
			for (auto n : globals)
				if (!td && n->type == AST_TYPEDEF && n->str == wt->str)
					td = n;
			AstNode *unq = nullptr;
			int unq_count = 0;
			for (auto pk : pkgs)
				for (auto &inner : pk->children) {
					if (td || !inner || inner->type != AST_TYPEDEF)
						continue;
					std::string sn = short_name(inner->str);
					if (inner->str == wt->str || pk->str + "::" + sn.substr(1) == wt->str)
						td = inner.get();
					else if (wt->str.find("::") == std::string::npos && sn == wt->str && inner.get() != unq)
						unq = inner.get(), unq_count++;
				}
			if (!td && unq_count == 1)
				td = unq;
			AstNode *t = (td && !td->children.empty()) ? td->children[0].get() : nullptr;
			if (t && (t->type == AST_STRUCT || t->type == AST_UNION))
				return t->attributes.count(ID(sv_elem_type)) ? nullptr : t;
			if (t && t->type == AST_WIRE)
				return struct_of(t, depth + 1);
			return nullptr;
		};
		auto packed_of = [](AstNode *n) {
			std::vector<std::tuple<int, int, bool>> d;
			for (size_t k = std::max(n->unpacked_dimensions, 0); k < n->dimensions.size(); k++)
				d.emplace_back(n->dimensions[k].range_right, n->dimensions[k].range_width, n->dimensions[k].range_swapped);
			return d;
		};
		std::function<void(AstNode*, const std::string&)> member_dims = [&](AstNode *snode, const std::string &prefix) {
			for (auto &m : snode->children) {
				if (!m || m->str.empty())
					continue;
				std::string mname = prefix + m->str;
				if (m->type != AST_STRUCT && m->type != AST_UNION && m->type != AST_STRUCT_ITEM)
					continue;
				// a struct / union node is one vector unless it is a packed
				// array of a struct type (its dimensions are appended on
				// every simplify pass otherwise)
				auto d = packed_of(m.get());
				if (m->type != AST_STRUCT_ITEM && !m->attributes.count(ID(sv_elem_range)))
					d.clear();
				if (d.size() > 1 && m->unpacked_dimensions <= 0)
					module->packed_dims[mname] = d;
				// fe192b: a one-dimensional member not declared [N-1:0]
				// (`logic [0:3] rdata'): its range, for a reference's
				// declaration (bit selects through it)
				if (d.size() == 1 && m->type == AST_STRUCT_ITEM && m->unpacked_dimensions <= 0 &&
						(std::get<0>(d[0]) != 0 || std::get<2>(d[0])))
					module->packed_dims[mname] = d;
				if (m->type != AST_STRUCT_ITEM)
					member_dims(m.get(), mname + ".");
			}
		};
		for (const auto &node : ast->children)
			if (node->type == AST_ENUM)
				for (auto &item : node->children)
					if (item && item->type == AST_ENUM_ITEM && !item->children.empty() && item->children[0] &&
							item->children[0]->type == AST_CONSTANT)
						module->enum_items[item->str] = {item->children[0]->bitsAsConst(), item->children[0]->is_signed};
		for (const auto &node : ast->children)
			if (node->type == AST_WIRE)
				if (AstNode *snode = struct_of(node.get(), 0))
					if (node->range_valid) {
						std::vector<std::tuple<std::string, int, int, bool>> out;
						members(snode, std::string(), out);
						// the layout spans the whole wire (not, e.g., one
						// element of a packed array of the struct)
						int hi = -1;
						for (auto &e : out)
							hi = std::max(hi, std::get<1>(e) + std::get<2>(e));
						int wwidth = abs(node->range_left - node->range_right) + 1;
						if (!out.empty() && hi == wwidth) {
							module->struct_members[node->str] = std::move(out);
							member_dims(snode, node->str + ".");
						} else if (!out.empty() && hi > 0 && wwidth > hi && wwidth % hi == 0) {
							// fe178: one element of a packed array of the struct
							module->struct_elem_members[node->str] = std::move(out);
						}
					}
		for (const auto &node : ast->children)
			if (node->type == AST_WIRE || node->type == AST_PARAMETER || node->type == AST_LOCALPARAM) {
				auto d = packed_of(node.get());
				if (d.size() > 1)
					module->packed_dims[node->str] = d;
			}
		for (const auto &node : ast->children)
			if (node->type == AST_MEMORY && node->children.size() == 2 && node->children[0] && node->children[1] &&
					node->children[0]->type == AST_RANGE && node->children[1]->type == AST_RANGE &&
					node->children[0]->range_valid && node->children[1]->range_valid &&
					node->children[0]->range_right == 0 && node->children[0]->range_left >= 0 &&
					!node->children[0]->range_swapped && packed_of(node.get()).size() <= 1 && node->unpacked_dimensions <= 1)
			{
				// the declared order, as fe193's sv_mem_left/right
				int ml = node->children[1]->range_left, mr = node->children[1]->range_right;
				if (node->children[1]->range_swapped)
					std::swap(ml, mr);
				module->mem_shapes[node->str] = {ml, mr, node->is_signed};
			}
	}
	module->ast = std::move(ast_before_simplify);
	module->nolatches = flag_nolatches;
	module->nomeminit = flag_nomeminit;
	module->nomem2reg = flag_nomem2reg;
	module->mem2reg = flag_mem2reg;
	module->noblackbox = flag_noblackbox;
	module->lib = flag_lib;
	module->nowb = flag_nowb;
	module->noopt = flag_noopt;
	module->icells = flag_icells;
	module->pwires = flag_pwires;
	module->autowire = flag_autowire;
	module->formal = keep_sva_cells;
	module->svmode = sv_mode_but_global_and_used_for_literally_one_condition;
	module->fixup_ports();

	if (flag_dump_rtlil) {
		log("Dumping generated RTLIL:\n");
		log_module(module);
		log("--- END OF RTLIL DUMP ---\n");
	}

	design->add(current_module);
	return current_module;
}

// fe130: an interface member driven inside the interface (`assign',
// `initial', a declaration initializer) is not connected to what a module
// reads through an interface port or an interface instance: the reader's
// first elaboration declared the member implicitly (sv_degraded), and the
// re-derivation keeps that free wire while the interface's driver lands on a
// renamed copy (`c.bus.data' vs `c.bus.data_1'; stock yosys 0.51 does the
// same).  The re-derivation dropped the mark, so ic3 gave verdicts on a free
// wire (hw-cbmc interface/port2, port6, port7).  Members driven from outside
// (a module assigning `bus.data') are connected correctly, so the mark is only
// carried when an interface has logic of its own.
// fe174a: logic counts only where it drives a member: a public wire that is
// not a package variable's copy (`pkg::v', which every module gets: uvm_pkg's
// `uvm_global_random_seed = $urandom' made every interface of a -DUVM read
// "have logic", and every reader through a top interface port degraded)
static bool intf_drives_member(const RTLIL::SigSpec &s)
{
	for (auto &c : s.chunks())
		if (c.wire && c.wire->name.isPublic() && c.wire->name.str().find("::") == std::string::npos &&
				!c.wire->has_attribute(ID(sv_clockvar)))
			return true;
	return false;
}

static bool intf_case_drives_member(const RTLIL::CaseRule *cs)
{
	for (auto &a : cs->actions)
		if (intf_drives_member(a.first))
			return true;
	for (auto sw : cs->switches)
		for (auto c : sw->cases)
			if (intf_case_drives_member(c))
				return true;
	return false;
}

static bool interface_has_logic(RTLIL::Module *intf)
{
	if (!intf)
		return false;
	for (auto &conn : intf->connections())
		if (intf_drives_member(conn.first))
			return true;
	for (auto &it : intf->processes) {
		RTLIL::Process *pr = it.second;
		if (intf_case_drives_member(&pr->root_case))
			return true;
		for (auto sy : pr->syncs) {
			if (!sy->mem_write_actions.empty())
				return true;
			for (auto &a : sy->actions)
				if (intf_drives_member(a.first))
					return true;
		}
	}
	for (auto c : intf->cells()) {
		if (c->type == ID($scopeinfo) || c->get_bool_attribute(ID::is_interface))
			continue;
		// a submodule instance: logic
		if (!c->type.begins_with("$"))
			return true;
		for (auto &p : c->connections())
			if (c->output(p.first) && intf_drives_member(p.second))
				return true;
	}
	for (auto w : intf->wires())
		if (w->attributes.count(ID::init) && intf_drives_member(RTLIL::SigSpec(w)))
			return true;
	return false;
}

static void carry_degraded(RTLIL::Module *from, RTLIL::Module *to)
{
	IdString attr = IdString("\\sv_degraded");
	if (!from || !to || from == to || !from->attributes.count(attr))
		return;
	std::string add = from->attributes.at(attr).decode_string();
	std::string cur = to->attributes.count(attr) ? to->attributes.at(attr).decode_string() : std::string();
	if (add.empty() || cur.find(add) != std::string::npos)
		return;
	to->attributes[attr] = RTLIL::Const(cur.empty() ? add : cur + "; " + add);
}

RTLIL::Module *
AST_INTERNAL::process_and_replace_module(RTLIL::Design *design,
                                         RTLIL::Module *old_module,
                                         AST::AstNode *new_ast,
                                         std::unique_ptr<AstNode> original_ast)
{
	// The old module will be deleted. Rename and mark for deletion, using
	// a static counter to make sure we get a unique name.
	static unsigned counter;
	std::ostringstream new_name;
	new_name << old_module->name.str()
		 << "_before_process_and_replace_module_"
		 << counter;
	++counter;

	design->rename(old_module, new_name.str());
	old_module->set_bool_attribute(ID::to_delete);

	// Check if the module was the top module. If it was, we need to remove
	// the top attribute and put it on the new module.
	// fe197: or `top', which a replacement earlier in the same hierarchy
	// iteration put on it (resolve_hierrefs rederives the top with an input
	// port, then expand_interfaces replaces that module again): left there,
	// hierarchy took the module being deleted for the top and used it after
	// it was freed
	bool is_top = false;
	if (old_module->get_bool_attribute(ID::initial_top) || old_module->get_bool_attribute(ID::top)) {
		old_module->attributes.erase(ID::initial_top);
		old_module->attributes.erase(ID::top);
		is_top = true;
	}

	// Generate RTLIL from AST for the new module and add to the design:
	RTLIL::Module* new_module = process_module(design, new_ast, false, std::move(original_ast));

	if (is_top)
		new_module->set_bool_attribute(ID::top);

	return new_module;
}

// renames identifiers in tasks and functions within a package
static void rename_in_package_stmts(AstNode *pkg)
{
	// name -> the package that owns it: this one for its own items, the
	// source package for an imported clone's (`import pa::*` then `N` in a
	// function's types: it is pa::N, and pb::N named nothing once the
	// clones were dropped -- OpenTitan otp_ctrl_part_pkg's
	// `part_access_t [NumPart-1:0]`, NumPart from otp_ctrl_reg_pkg)
	std::unordered_map<std::string, std::string> idents;
	// the items of the package's enums too (`case (t) SecdedHsiao:` in
	// cva6 prim_secded_pkg::get_synd_width): they sit under an AST_ENUM,
	// and left bare a call from outside the package read them as implicit
	// wires (the constant call "did not evaluate", the inlined one read 0).
	// Not those of an imported package's clones (`import i3c_consts_pkg::*`
	// in i3c_pkg): the clones are dropped again, and the item keeps its
	// own package's name
	std::function<void(AstNode*)> collect_enum_items = [&](AstNode *node) {
		for (auto& c : node->children) {
			if (!c || c->type == AST_FUNCTION || c->type == AST_TASK)
				continue;
			if (c->type == AST_ENUM_ITEM)
				idents.emplace(c->str, pkg->str);
			collect_enum_items(c.get());
		}
	};
	for (auto& item : pkg->children) {
		if (item->attributes.count(IdString("\\pkg_scope_clone")))
			continue;
		idents[item->str] = pkg->str;
		if (item->type != AST_FUNCTION && item->type != AST_TASK)
			collect_enum_items(item.get());
	}
	// imported clones after the package's own items: a local declaration
	// keeps its name (26.3)
	for (auto& item : pkg->children)
		if (item->attributes.count(IdString("\\pkg_scope_clone")) && item->attributes.count(IdString("\\pkg_import_from")))
			idents.emplace(item->str, item->attributes.at(IdString("\\pkg_import_from"))->str);
	std::function<void(std::unique_ptr<AstNode>&)> rename =
		[&rename, &idents, pkg](std::unique_ptr<AstNode>& node) {
			for (auto& child : node->children) {
				// an already-qualified name (`config_pkg::cfg_t`, also the
				// name of a typedef cloned in from an imported package)
				// is not this package's to prefix again (register v3 D13:
				// `build_config_pkg::config_pkg::cva6_cfg_t`)
				// fe218: an internal name (`$urandom$1', the hidden wire of
				// a package variable's `= $urandom' initializer) is cloned
				// with that name; qualifying it as `\pk::urandom$1' bound the
				// reference to a dummy wire, a 1-bit free value
				auto it = child->str.empty() || child->str[0] != '\\' || child->str.find("::") != std::string::npos ? idents.end() : idents.find(child->str);
				if (it != idents.end())
					child->str = it->second + "::" + child->str.substr(1);
				rename(child);
			}
	};
	// fe119: a package variable's initializer (`logic [7:0] v = 8'h5a;') is
	// a package-level initial block assigning the bare name; the variable is
	// cloned into each module as `p::v', so the unrenamed block drove a
	// separate `\\v' and the clone lost its initial value
	for (auto& item : pkg->children)
		if (item->type == AST_FUNCTION || item->type == AST_TASK || item->type == AST_INITIAL)
			rename(item);
}

// IEEE 1800-2017 23.11 bind: instances tagged sv_bind_target by the parser
// wait here until their target module's AST is seen (a later read_verilog
// may define it).  Unresolved ones are listed in the design scratchpad;
// `hierarchy` warns about every one still unattached, so a bound checker
// never vanishes silently.
static std::vector<std::unique_ptr<AstNode>> pending_binds;

static std::string bind_target_of(const AstNode *n)
{
	auto it = n->attributes.find(ID(sv_bind_target));
	return (it == n->attributes.end() || !it->second) ? std::string() : it->second->str;
}

// fe104: an upward name into a struct-typed variable of the target
// (caliptra fv_sha256 `sha256.hwif_in.SHA256_STATUS.READY.next`,
// `sha256.hwif_in.SHA256_DIGEST[digest_position].DIGEST.hwclr`) is a member
// select, which the hierarchy-time upward resolution (instance paths down
// to a wire) cannot follow: it stayed an implicitly declared free wire.
// The checker gets an input port `\<tgt>.<var>' of the variable's type
// (package-qualified through the target's imports) connected by the bound
// instance to the variable, so every member path, with any index, is an
// ordinary member select of that port.
static std::string bind_qualified_type(RTLIL::Design *design, AstNode *ast, const AstNode *tast, const std::string &tname)
{
	if (tname.find("::") != std::string::npos)
		return tname;
	std::string bare = tname.substr(1);
	auto pkg_has = [&](const AstNode *pkg) {
		for (auto &c : pkg->children)
			if (c && c->type == AST_TYPEDEF && (c->str == pkg->str + "::" + bare || c->str == "\\" + bare))
				return true;
		return false;
	};
	for (auto &imp : tast->children) {
		if (!imp || imp->type != AST_IMPORT)
			continue;
		for (auto &c : ast->children)
			if (c && c->type == AST_PACKAGE && c->str == imp->str && pkg_has(c.get()))
				return imp->str + "::" + bare;
		for (auto &c : design->verilog_packages)
			if (c && c->type == AST_PACKAGE && c->str == imp->str && pkg_has(c.get()))
				return imp->str + "::" + bare;
	}
	return std::string();
}

static void bind_upward_struct_refs(RTLIL::Design *design, AstNode *ast, AstNode *chk, AstNode *cell, const AstNode *tast, const std::string &tgt)
{
	std::string prefix = tgt + ".";
	std::set<std::string> vars;
	std::function<void(const AstNode *)> walk = [&](const AstNode *n) {
		if ((n->type == AST_IDENTIFIER || n->type == AST_PREFIX) && n->str.compare(0, prefix.size(), prefix) == 0) {
			std::string rest = n->str.substr(prefix.size());
			size_t end = rest.find_first_of(".[");
			// a member select: something follows the variable name
			if (end != std::string::npos && rest[end] == '.')
				vars.insert(rest.substr(0, end));
			else if (n->type == AST_PREFIX && end == std::string::npos)
				vars.insert(rest);
		}
		for (auto &c : n->children)
			if (c)
				walk(c.get());
	};
	walk(chk);
	int max_port_id = 0;
	for (auto &c : chk->children)
		if (c && c->type == AST_WIRE && c->port_id > max_port_id)
			max_port_id = c->port_id;
	for (auto &v : vars) {
		std::string pname = prefix + v;
		const AstNode *decl = nullptr;
		bool other = false;
		for (auto &c : tast->children) {
			if (!c || c->str != "\\" + v)
				continue;
			if (c->type == AST_WIRE)
				decl = c.get();
			else
				other = true;
		}
		// a plain struct variable: no unpacked dimensions, a named type
		if (!decl || other || decl->type != AST_WIRE || decl->children.size() != 1 ||
				decl->children[0]->type != AST_WIRETYPE)
			continue;
		std::string tname = bind_qualified_type(design, ast, tast, decl->children[0]->str);
		if (tname.empty())
			continue;
		bool have = false;
		for (auto &c : chk->children)
			if (c && c->type == AST_WIRE && c->str == pname)
				have = true;
		if (!have) {
			auto w = std::make_unique<AstNode>(chk->location, AST_WIRE, decl->children[0]->clone());
			w->children[0]->str = tname;
			w->str = pname;
			w->is_input = true;
			w->is_logic = true;
			w->is_custom_type = true;
			w->is_signed = decl->is_signed;
			w->port_id = ++max_port_id;
			chk->children.push_back(std::move(w));
		}
		// `u_chk()' is one empty positional argument: drop it so the named
		// connection is not mixed with a positional one
		cell->children.erase(std::remove_if(cell->children.begin(), cell->children.end(), [](const std::unique_ptr<AstNode> &c) {
			return c && c->type == AST_ARGUMENT && c->str.empty() && c->children.empty();
		}), cell->children.end());
		auto arg = std::make_unique<AstNode>(cell->location, AST_ARGUMENT, std::make_unique<AstNode>(cell->location, AST_IDENTIFIER));
		arg->str = pname;
		arg->children[0]->str = "\\" + v;
		cell->children.push_back(std::move(arg));
		log("Bound instance of `%s' in `%s': `%s' is the target's variable `%s' (%s), connected as a port.\n",
				log_id(chk->str), log_id(tgt), log_id(pname), v.c_str(), log_id(tname));
	}
}

// fe103: IEEE 1800-2017 23.8 upward names in a bound checker can name the
// target's parameters (caliptra `logic [ecc_arith_unit.REG_SIZE-1:0]`,
// `$clog2(sha256.BLOCK_NO)`), which a constant expression needs at
// elaboration.  For each `\<target>.<X>' in the checker (a module of this
// read) where X is a parameter or localparam of the target, the checker
// gets a parameter of that exact name with no default (so it waits for a
// derivation) and the bound instance overrides it with `X', evaluated in
// the target, so a derived target passes its own value.
static void bind_upward_params(RTLIL::Design *design, AstNode *ast, AstNode *cell, const AstNode *tast, const std::string &tgt)
{
	std::string ctype;
	for (auto &c : cell->children)
		if (c && c->type == AST_CELLTYPE)
			ctype = c->str;
	AstNode *chk = nullptr;
	for (auto &m : ast->children)
		if (m && (m->type == AST_MODULE || m->type == AST_INTERFACE) && m->str == ctype)
			chk = m.get();
	if (!chk)
		return;
	pool<std::string> tparams;
	for (auto &c : tast->children)
		if (c && (c->type == AST_PARAMETER || c->type == AST_LOCALPARAM))
			tparams.insert(c->str);
	std::string prefix = tgt + ".";
	std::set<std::string> names;
	std::function<void(const AstNode *)> walk = [&](const AstNode *n) {
		if (n->type == AST_IDENTIFIER && n->str.compare(0, prefix.size(), prefix) == 0) {
			std::string rest = n->str.substr(prefix.size());
			if (!rest.empty() && rest.find_first_of(".[") == std::string::npos && tparams.count("\\" + rest))
				names.insert(rest);
		}
		for (auto &c : n->children)
			if (c)
				walk(c.get());
	};
	walk(chk);
	bind_upward_struct_refs(design, ast, chk, cell, tast, tgt);
	for (auto &x : names) {
		std::string pname = prefix + x;
		bool have = false;
		for (auto &c : chk->children)
			if (c && c->type == AST_PARAMETER && c->str == pname)
				have = true;
		if (!have) {
			auto p = std::make_unique<AstNode>(chk->location, AST_PARAMETER);
			p->str = pname;
			chk->children.push_back(std::move(p));
		}
		auto ps = std::make_unique<AstNode>(cell->location, AST_PARASET, std::make_unique<AstNode>(cell->location, AST_IDENTIFIER));
		ps->str = pname;
		ps->children[0]->str = "\\" + x;
		cell->children.insert(cell->children.begin() + 1, std::move(ps));
		log("Bound instance of `%s' in `%s': `%s' is the target's parameter `%s'.\n",
				log_id(ctype), log_id(tgt), log_id(pname), x.c_str());
	}
}

static void apply_binds(RTLIL::Design *design, AstNode *ast)
{
	std::vector<std::unique_ptr<AstNode>> binds;
	binds.swap(pending_binds);
	// fe185: also a bind inside a generate block (it used to stay there,
	// an ordinary instance of the enclosing scope: `generate if (SECURE)
	// begin bind cv32e40s_dummy_instr : ... end'); one under a generate
	// loop is applied unconditionally, which is a degradation of the
	// target (reported when it is elaborated, see AST_CELL).  fe187: one
	// under a generate if/case leaves a marker wire in its place (generated
	// only where the branch is taken, in each derived scope module);
	// `hierarchy' keeps the bound instance where the branch is taken in
	// every instance of the scope, drops it where in none
	static int guard_counter = 0;
	auto take = [&](auto &&self, AstNode *scope, const std::string &scope_mod, bool conditional, bool loop) -> void {
		for (auto &c : scope->children) {
			if (!c)
				continue;
			if (c->type == AST_CELL && c->attributes.count(ID(sv_bind_target))) {
				if (loop)
					c->set_attribute(ID(sv_bind_degrade), AstNode::mkconst_str(c->location,
							"bind inside a loop generate block is applied unconditionally"));
				else if (conditional && !scope_mod.empty()) {
					std::string k = stringf("%d", ++guard_counter);
					c->set_attribute(ID(sv_bind_guard), AstNode::mkconst_str(c->location, k));
					c->set_attribute(ID(sv_bind_guard_scope), AstNode::mkconst_str(c->location, scope_mod));
					auto w = std::make_unique<AstNode>(c->location, AST_WIRE);
					w->str = "\\$bind_live$" + k;
					w->set_attribute(ID(sv_bind_live), AstNode::mkconst_str(c->location, k));
					binds.push_back(std::move(c));
					c = std::move(w); // in the bind's place (a GENIF's branch stays its branch)
					continue;
				}
				binds.push_back(std::move(c));
				continue;
			}
			if (c->type == AST_GENBLOCK)
				self(self, c.get(), scope_mod, conditional, loop);
			else if (c->type == AST_GENIF || c->type == AST_GENCASE || c->type == AST_COND)
				self(self, c.get(), scope_mod, true, loop);
			else if (c->type == AST_GENFOR)
				self(self, c.get(), scope_mod, true, true);
		}
		scope->children.erase(std::remove(scope->children.begin(), scope->children.end(), nullptr), scope->children.end());
	};
	take(take, ast, std::string(), false, false);
	for (auto &child : ast->children)
		if (child && (child->type == AST_MODULE || child->type == AST_INTERFACE))
			take(take, child.get(), child->str, false, false);
	dict<std::string, std::vector<std::unique_ptr<AstNode>>> to_existing;
	for (auto &b : binds) {
		std::string tgt = bind_target_of(b.get());
		if (tgt.find('.') != std::string::npos)
			b->input_error("bind to the instance path `%s' is not supported (bind to a module name).\n", tgt.c_str());
		AstNode *mod = nullptr;
		for (auto &child : ast->children)
			if (child && (child->type == AST_MODULE || child->type == AST_INTERFACE) && child->str == tgt)
				mod = child.get();
		const AstNode *tast = mod;
		if (!tast) {
			auto *tam = dynamic_cast<AST::AstModule *>(design->module(tgt));
			if (!tam)
				tam = dynamic_cast<AST::AstModule *>(design->module("$abstract" + tgt));
			if (tam && tam->ast)
				tast = tam->ast.get();
		}
		if (tast)
			bind_upward_params(design, ast, b.get(), tast, tgt);
		if (mod) {
			b->attributes.erase(ID(sv_bind_target));
			mod->children.push_back(std::move(b));
		} else if (dynamic_cast<AST::AstModule *>(design->module(tgt)) ||
				dynamic_cast<AST::AstModule *>(design->module("$abstract" + tgt))) {
			b->attributes.erase(ID(sv_bind_target));
			to_existing[tgt].push_back(std::move(b));
		} else {
			pending_binds.push_back(std::move(b));
		}
	}
	// a target elaborated by an earlier read_verilog: re-elaborate it from
	// its stored AST with the bound instances added
	for (auto &it : to_existing) {
		bool abstract = design->module(it.first) == nullptr;
		RTLIL::Module *old = design->module(abstract ? "$abstract" + it.first : it.first);
		auto *am = dynamic_cast<AST::AstModule *>(old);
		log_assert(am && am->ast);
		std::unique_ptr<AstNode> nast = am->ast->clone();
		for (auto &b : it.second)
			nast->children.push_back(std::move(b));
		log("Re-elaborating `%s' with %d bound instance(s).\n", log_id(old->name), GetSize(it.second));
		bool saved_formal = keep_sva_cells, saved_sv = sv_mode_but_global_and_used_for_literally_one_condition;
		keep_sva_cells = am->formal;
		sv_mode_but_global_and_used_for_literally_one_condition = am->svmode;
		design->remove(old);
		process_module(design, nast.get(), abstract, nullptr, false);
		keep_sva_cells = saved_formal;
		sv_mode_but_global_and_used_for_literally_one_condition = saved_sv;
		current_ast_mod = nullptr;
	}
	std::string names;
	for (auto &b : pending_binds)
		names += (names.empty() ? "" : ", ") + RTLIL::unescape_id(bind_target_of(b.get()));
	design->scratchpad_set_string("verilog.pending_binds", names);
	if (!names.empty())
		log_warning("bind target(s) %s not defined yet: the bound instances wait for a later read_verilog "
				"(hierarchy reports them unattached if they are never defined).\n", names.c_str());
}

// create AstModule instances for all modules in the AST tree and add them to 'design'
std::vector<std::string> AST::wildcard_exports(const AstNode *pkg)
{
	std::vector<std::string> out;
	if (!pkg || !pkg->attributes.count(ID(sv_export_pkgs)))
		return out;
	auto add = [&](std::string n) {
		size_t sep = n.rfind("::");
		if (sep != std::string::npos)
			n = "\\" + n.substr(sep + 2);
		if (!n.empty() && n[0] != '\\')
			n = "\\" + n;
		if (std::find(out.begin(), out.end(), n) == out.end())
			out.push_back(n);
	};
	std::string list = pkg->attributes.at(ID(sv_export_pkgs))->str;
	size_t pos = 0;
	while (pos <= list.size()) {
		size_t comma = list.find(',', pos);
		std::string item = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
		if (item == "*") {
			// every package this package imports
			for (auto &c : pkg->children)
				if (c && c->type == AST_IMPORT)
					add(c->str);
		} else if (!item.empty())
			add(item);
		if (comma == std::string::npos)
			break;
		pos = comma + 1;
	}
	return out;
}

void AST::process(RTLIL::Design *design, AstNode *ast, bool nodisplay, bool dump_ast1, bool dump_ast2, bool no_dump_ptr, bool dump_vlog1, bool dump_vlog2, bool dump_rtlil,
		bool nolatches, bool nomeminit, bool nomem2reg, bool mem2reg, bool noblackbox, bool lib, bool nowb, bool noopt, bool icells, bool pwires, bool nooverwrite, bool overwrite, bool defer, bool autowire)
{
	current_ast = ast;
	current_ast_mod = nullptr;
	flag_nodisplay = nodisplay;
	flag_dump_ast1 = dump_ast1;
	flag_dump_ast2 = dump_ast2;
	flag_no_dump_ptr = no_dump_ptr;
	flag_dump_vlog1 = dump_vlog1;
	flag_dump_vlog2 = dump_vlog2;
	flag_dump_rtlil = dump_rtlil;
	flag_nolatches = nolatches;
	flag_nomeminit = nomeminit;
	flag_nomem2reg = nomem2reg;
	flag_mem2reg = mem2reg;
	flag_noblackbox = noblackbox;
	flag_lib = lib;
	flag_nowb = nowb;
	flag_noopt = noopt;
	flag_icells = icells;
	flag_pwires = pwires;
	flag_autowire = autowire;

	ast->fixup_hierarchy_flags(true);

	log_assert(current_ast->type == AST_DESIGN);
	apply_binds(design, ast);
	bool has_module = false;
	for (const auto& child : current_ast->children)
		if (child && (child->type == AST_MODULE || child->type == AST_INTERFACE))
			has_module = true;
	// the $sv_unit module made here already holds this unit's items; it must
	// not get them a second time as globals (a duplicate wire, and a
	// "Cannot add procedural assertion" for a named unit-scope assertion)
	AstNode *unit_mod = nullptr;
	size_t unit_globals_from = design->verilog_globals.size();
	if (!has_module && !current_ast->children.empty()) {
		auto unit = std::make_unique<AstNode>(current_ast->location, AST_MODULE);
		unit->str = "\\$sv_unit";
		std::vector<std::unique_ptr<AstNode>> kept;
		for (auto& child : current_ast->children) {
			if (child && child->type == AST_PACKAGE)
				kept.push_back(std::move(child));
			else if (child) {
				// Compilation-unit declarations must remain visible to later
				// read_verilog invocations (IEEE compilation-unit semantics,
				// e.g. tests/verilog/typedef_across_files.ys).  Register them
				// as globals like module-free AST roots always did, and give
				// repeated units unique module names to avoid re-definition.
				if (child->type == AST_PARAMETER)
					child->type = AST_LOCALPARAM; // cannot be overridden
				design->verilog_globals.push_back(child->clone_rebased());
				unit->children.push_back(std::move(child));
			}
		}
		if (!unit->children.empty()) {
			while (design->has(unit->str))
				unit->str += "$";
			unit_mod = unit.get();
			kept.push_back(std::move(unit));
		}
		current_ast->children = std::move(kept);
	}
	// Pass 1: register every package in this compilation unit before any
	// module is elaborated.  Module bodies may import a package that is
	// declared later in the same read_verilog invocation (IEEE 1800
	// compilation-unit semantics); deferring package registration until
	// after module processing would degrade those imports to implicit nets.
	for (const auto& child : current_ast->children)
	{
		if (child->type == AST_PACKAGE) {
			// A package-scope queue variable (`T q[$];`, IEEE 1800-2017 7.10)
			// is dynamic, simulation-only storage: the `$' bound would be an
			// undeclared identifier and the strict frontend refused the whole
			// package (UVM's `uvm_core_state m_uvm_core_state[$];' in
			// uvm_object_globals.svh, touched only by class code).  A variable
			// of class type is a handle, simulation-only too (UVM's
			// `uvm_seed_map uvm_random_seed_table_lookup [0:0];').  Replace the
			// variable by a 1-bit placeholder tagged sv_sim_only_storage (a
			// typedef of either kind is dropped, and names a sim-only type):
			// simplify refuses any read that resolves to the placeholder,
			// qualified or through an import, so nothing is silently modeled.
			{
				std::set<std::string> class_names;
				for (auto &c : child->children)
					if (c && c->type == AST_CLASS)
						class_names.insert(c->str);
				for (auto &pk : design->verilog_packages)
					for (auto &c : pk->children)
						if (c && c->type == AST_CLASS) {
							class_names.insert(c->str);
							class_names.insert(pk->str + "::" + c->str.substr(1));
						}
				std::function<bool(const AstNode*)> has_dollar = [&](const AstNode *n) {
					if (n->type == AST_IDENTIFIER && n->str == "\\$")
						return true;
					for (auto &c : n->children)
						if (c && has_dollar(c.get()))
							return true;
					return false;
				};
				auto &pc = child->children;
				std::set<std::string> dropped;
				for (auto it = pc.begin(); it != pc.end(); ) {
					AstNode *n = it->get();
					const char *what = nullptr;
					std::string handle_class;
					// a typedef of a class type (`typedef uvm_object_string_pool
					// #(uvm_barrier) uvm_barrier_pool;') names a class too
					const AstNode *decl = n;
					if (n && n->type == AST_TYPEDEF && !n->children.empty() && n->children[0] &&
							(n->children[0]->type == AST_WIRE || n->children[0]->type == AST_MEMORY))
						decl = n->children[0].get();
					if (n && decl && (decl->type == AST_WIRE || decl->type == AST_MEMORY))
						for (auto &c : decl->children) {
							if (c && (c->type == AST_RANGE || c->type == AST_MULTIRANGE) && has_dollar(c.get()))
								what = n->type == AST_TYPEDEF ? "queue typedef" : "queue";
							if (c && c->type == AST_WIRETYPE && class_names.count(c->str)) {
								what = n->type == AST_TYPEDEF ? "class typedef" : "variable of simulation-only type";
								handle_class = c->str;
							}
						}
					if (what && n->type == AST_TYPEDEF)
						class_names.insert(n->str);
					if (what) {
						log("Dropping package `%s' %s `%s' (simulation-only).\n",
								child->str.c_str() + 1, what, n->str.c_str() + 1);
						if (n->type == AST_TYPEDEF) {
							it = pc.erase(it);
							continue;
						}
						auto ph = std::make_unique<AstNode>(n->location, AST_WIRE);
						ph->str = n->str;
						ph->set_attribute(ID(sv_sim_only_storage), AstNode::mkconst_int(n->location, 1, false));
						// fe216: a handle's class, for its method calls
						// (simplify's class_method_input_only)
						if (!handle_class.empty() && decl->type == AST_WIRE)
							ph->set_attribute(ID(sv_sim_only_class), AstNode::mkconst_str(n->location, handle_class));
						dropped.insert(n->str);
						*it = std::move(ph);
					}
					++it;
				}
				// fe204: the declaration assignment of a dropped variable
				// (`uvml_hrtbt_mon_c uvml_default_hrtbt = new("...");') goes
				// with it: it only initializes the simulation-only handle.
				// The parser makes it a continuous assign, or for a variable
				// an initial block holding the one assignment.
				auto drops_init = [&](const AstNode *n) {
					auto lhs_dropped = [&](const AstNode *a) {
						return a && (a->type == AST_ASSIGN || a->type == AST_ASSIGN_LE || a->type == AST_ASSIGN_EQ) &&
								!a->children.empty() && a->children[0] && a->children[0]->type == AST_IDENTIFIER &&
								dropped.count(a->children[0]->str);
					};
					if (!n)
						return false;
					if (n->type == AST_ASSIGN)
						return lhs_dropped(n);
					if (n->type == AST_INITIAL && n->children.size() == 1 && n->children[0] &&
							n->children[0]->type == AST_BLOCK && n->children[0]->children.size() == 1)
						return lhs_dropped(n->children[0]->children[0].get());
					return false;
				};
				for (auto it = pc.begin(); it != pc.end(); ) {
					if (drops_init(it->get())) {
						it = pc.erase(it);
						continue;
					}
					++it;
				}
			}
			// A package body may reference EARLIER packages by qualified
			// name (`localparam W = prim_util_pkg::vbits(N);` is all over
			// OpenTitan).  Modules get those names from the clones appended
			// below; packages used to get nothing, so the call was an
			// "unresolved function" that became constant 0 -- silently
			// until register v3 B4.  Inject the same qualified clones,
			// tagged, and drop them again before this package is
			// registered so it exports only its own members.
			IdString scope_clone = IdString("\\pkg_scope_clone");
			for (auto& n : design->verilog_packages) {
				for (auto &o : n->children) {
					auto cloned_node = o->clone();
					if (cloned_node->type == AST_ENUM) {
						for (auto &e : cloned_node->children) {
							log_assert(e->type == AST_ENUM_ITEM);
							e->str = n->str + std::string("::") + e->str.substr(1);
						}
					} else if (!cloned_node->str.empty() && cloned_node->str[0] == '\\') {
						cloned_node->str = n->str + std::string("::") + cloned_node->str.substr(1);
					}
					cloned_node->attributes[scope_clone] = AstNode::mkconst_int(cloned_node->location, 1, false);
					child->children.push_back(std::move(cloned_node));
				}
			}
			// A package's own `import other::*` / `import other::name` (register
			// v3 D7a): the module-level import machinery runs only for
			// modules, so a package body calling an imported function by its
			// bare name was an "unresolved function".  Inject BARE-named
			// clones of the imported members the same way, tagged and dropped
			// again below.
			std::vector<std::unique_ptr<AstNode>> import_clones;   // appended after the loop: never grow the vector being iterated
			for (auto& imp : child->children) {
				if (!imp || imp->type != AST_IMPORT)
					continue;
				bool wildcard = imp->children.empty();
				std::set<std::string> items;
				for (auto& it : imp->children)
					if (it)
						items.insert(it->str);
				// fe205: the imported package and those it re-exports
				// (`export p::*;', 26.6), transitively
				std::set<std::string> from{imp->str};
				{
					std::vector<std::string> todo{imp->str};
					while (!todo.empty()) {
						std::string pn = todo.back();
						todo.pop_back();
						for (auto &n : design->verilog_packages)
							if (n->str == pn)
								for (auto &e : wildcard_exports(n.get()))
									if (from.insert(e).second)
										todo.push_back(e);
					}
				}
				for (auto& n : design->verilog_packages) {
					if (!from.count(n->str))
						continue;
					for (auto &o : n->children) {
						if (!o || o->str.empty())
							continue;
						if (!wildcard && !items.count(o->str))
							continue;
						auto cloned_node = o->clone();
						cloned_node->attributes[scope_clone] = AstNode::mkconst_int(cloned_node->location, 1, false);
						// the package it came from, for rename_in_package_stmts
						cloned_node->attributes[IdString("\\pkg_import_from")] = AstNode::mkconst_str(cloned_node->location, n->str);
						import_clones.push_back(std::move(cloned_node));
					}
				}
			}
			for (auto& c : import_clones)
				child->children.push_back(std::move(c));
			// process enum/other declarations
			current_ast_mod = child.get();
			child->simplify(true, 1, -1, false);
			rename_in_package_stmts(child.get());
			child->children.erase(std::remove_if(child->children.begin(), child->children.end(),
					[&](const std::unique_ptr<AstNode> &c) { return c && c->attributes.count(scope_clone); }),
					child->children.end());
			design->verilog_packages.push_back(child->clone_rebased());
			current_ast_mod = nullptr;
			current_scope.clear();
		}
	}
	for (const auto& child : current_ast->children)
	{
		if (child->type == AST_MODULE || child->type == AST_INTERFACE)
		{
			size_t nglobals = child.get() == unit_mod ? unit_globals_from : design->verilog_globals.size();
			for (size_t i = 0; i < nglobals; i++)
				child->children.push_back(design->verilog_globals[i]->clone());

			// append nodes from previous packages using package-qualified names
			for (auto& n : design->verilog_packages) {
				for (auto &o : n->children) {
					auto cloned_node = o->clone();
					// log("cloned node %s\n", type2str(cloned_node->type));
					if (cloned_node->type == AST_ENUM) {
						for (auto &e : cloned_node->children) {
							log_assert(e->type == AST_ENUM_ITEM);
							e->str = n->str + std::string("::") + e->str.substr(1);
						}
					} else if (!cloned_node->str.empty() && cloned_node->str[0] == '\\') {
						cloned_node->str = n->str + std::string("::") + cloned_node->str.substr(1);
					}
					child->children.push_back(std::move(cloned_node));
				}
			}

			if (flag_icells && child->str.compare(0, 2, "\\$") == 0)
				child->str = child->str.substr(1);
			if (flag_permissive)
				child->attributes[IdString("\\sv_permissive")] = AstNode::mkconst_int(child->location, 1, false);

			bool defer_local = defer;
			if (!defer_local)
				for (const auto& node : child->children)
					if (node->type == AST_PARAMETER && param_has_no_default(node.get()))
					{
						log("Deferring `%s' because it contains parameter(s) without defaults.\n", child->str);
						defer_local = true;
						break;
					}


			if (defer_local)
				child->str = "$abstract" + child->str;

			if (design->has(child->str)) {
				RTLIL::Module *existing_mod = design->module(child->str);
				if (!nooverwrite && !overwrite && !existing_mod->get_blackbox_attribute()) {
					log_file_error(child->location.to_loc(), "Re-definition of module `%s'!\n", child->str);
				} else if (nooverwrite) {
					log("Ignoring re-definition of module `%s' at %s.\n",
							child->str.c_str(), child->loc_string().c_str());
					continue;
				} else {
					log("Replacing existing%s module `%s' at %s.\n",
							existing_mod->get_bool_attribute(ID::blackbox) ? " blackbox" : "",
							child->str.c_str(), child->loc_string().c_str());
					design->remove(existing_mod);
				}
			}

			process_module(design, child.get(), defer_local);
			current_ast_mod = nullptr;
		}
		else if (child->type == AST_PACKAGE) {
			// handled in pass 1 above
		}
		else {
			// must be global definition
			if (child->type == AST_PARAMETER)
				child->type = AST_LOCALPARAM; // cannot be overridden
			design->verilog_globals.push_back(child->clone_rebased());
			current_scope.clear();
		}
	}

	// fe191: the caller frees `ast' (the Verilog frontend, right after
	// this).  A later derive that skips loadconfig() -- no parameters, a
	// module derived only with its interfaces, from hierarchy -- read the
	// freed tree through current_ast in simplify (the let-name lookup): a
	// heap-use-after-free that crashed about one run in three.  Globals
	// live on in design->verilog_globals.
	current_ast = nullptr;
}

// An interface port with modport is specified like this:
//    <interface_name>.<modport_name>
// This function splits the interface_name from the modport_name, and fails if it is not a valid combination
std::pair<std::string,std::string> AST::split_modport_from_type(std::string name_type)
{
	std::string interface_type = "";
	std::string interface_modport = "";
	size_t ndots = std::count(name_type.begin(), name_type.end(), '.');
	// Separate the interface instance name from any modports:
	if (ndots == 0) { // Does not have modport
		interface_type = name_type;
	}
	else {
		std::stringstream name_type_stream(name_type);
		std::string segment;
		std::vector<std::string> seglist;
		while(std::getline(name_type_stream, segment, '.')) {
			seglist.push_back(segment);
		}
		if (ndots == 1) { // Has modport
			interface_type = seglist[0];
			interface_modport = seglist[1];
		}
		else { // Erroneous port type
			log_error("More than two '.' in signal port type (%s)\n", name_type);
		}
	}
	return std::pair<std::string,std::string>(interface_type, interface_modport);

}

AstNode * AST::find_modport(AstNode *intf, std::string name)
{
	for (auto &ch : intf->children)
		if (ch->type == AST_MODPORT)
			if (ch->str == name) // Modport found
				return ch.get();
	return NULL;
}

// Iterate over all wires in an interface and add them as wires in the AST module:
// fe145: an interface member declared with a user-defined type (`gpr_t gpr;`)
// became a plain vector in the module using the interface, so a member select
// through it (`r.gpr.rd0`) was an implicit 1-bit wire.  The member wire now
// keeps the type.  A type name is rewritten so it resolves in the module: a
// typedef of the interface itself is copied in as `<intfname>.<T>`, one from
// a package the interface imports becomes `p::T`, and a compilation-unit
// typedef (also in the module) stays as is.
static AstNode *find_typedef_child(AstNode *scope, const std::string &name)
{
	for (auto &c : scope->children)
		if (c->type == AST_TYPEDEF && c->str == name)
			return c.get();
	return nullptr;
}

// fe180: an enum typedef's template names its AST_ENUM (`enum_type' =
// `$enumN'), a sibling of the typedef in the interface; a copy of the
// typedef in the module needs that enum in the module's scope too, or
// simplify's annotateTypedEnums finds no enum (an assert: ibex's
// core_ibex_fcov_if, `typedef enum {...} instr_category_e;
// instr_category_e id_instr_category;', bound into ibex_core).  The
// enum's items get the instance prefix (`u_fcov_bind.InstrCategoryALU'):
// only the member's width and value names are needed, and the module's
// own names must not clash.
static void copy_intf_enums(AstNode *node, AstNode *intf_ast, const std::string &intfname, AstNode *module_ast)
{
	if (node->attributes.count(ID::enum_type)) {
		const std::string &en = node->attributes.at(ID::enum_type)->str;
		bool have = false;
		for (auto &c : module_ast->children)
			if (c->type == AST_ENUM && c->str == en)
				have = true;
		if (!have)
			for (auto &c : intf_ast->children)
				if (c->type == AST_ENUM && c->str == en) {
					auto copy = c->clone();
					for (auto &item : copy->children)
						if (item->type == AST_ENUM_ITEM)
							item->str = intfname + "." + item->str.substr(1);
					module_ast->children.push_back(std::move(copy));
					break;
				}
	}
	for (auto &c : node->children)
		copy_intf_enums(c.get(), intf_ast, intfname, module_ast);
}

static bool qualify_intf_types(RTLIL::Design *design, AstNode *node, AstNode *intf_ast, const std::string &intfname, AstNode *module_ast, int depth)
{
	if (depth > 16)
		return false;
	for (auto &c : node->children) {
		// fe154: a parameter or localparam of the interface (`W/XLEN-1' in
		// a member's range) is not visible in the module: substitute its
		// value, which in a derived interface is the instance's override
		if (c->type == AST_IDENTIFIER && c->children.empty()) {
			AstNode *par = nullptr;
			for (auto &ic : intf_ast->children)
				if ((ic->type == AST_PARAMETER || ic->type == AST_LOCALPARAM) && ic->str == c->str && !ic->children.empty())
					par = ic.get();
			if (par) {
				auto val = par->children[0]->clone();
				if (val->type != AST_CONSTANT) {
					auto wrap = std::make_unique<AstNode>(val->location, AST_NONE, std::move(val));
					if (!qualify_intf_types(design, wrap.get(), intf_ast, intfname, module_ast, depth + 1))
						return false;
					val = std::move(wrap->children[0]);
				}
				// the parameter's declared type applies to its value
				// (`localparam bit [1:0] N = W/8' is 0 for W=64): a
				// constant range becomes a size cast and the declared
				// signedness a $signed/$unsigned; any other type (a
				// typedef, several dimensions) is not substituted and
				// the member falls back to the plain vector
				for (size_t k = 1; k < par->children.size(); k++) {
					AstNode *t = par->children[k].get();
					if (t->type != AST_RANGE || t->children.size() != 2 ||
							t->children[0]->type != AST_CONSTANT || t->children[1]->type != AST_CONSTANT)
						return false;
					int msb = t->children[0]->asInt(true), lsb = t->children[1]->asInt(true);
					int width = (msb > lsb ? msb - lsb : lsb - msb) + 1;
					val = std::make_unique<AstNode>(val->location, AST_CAST_SIZE,
							AstNode::mkconst_int(val->location, width, true), std::move(val));
				}
				if (par->children.size() > 1 || par->is_signed)
					val = std::make_unique<AstNode>(val->location,
							par->is_signed ? AST_TO_SIGNED : AST_TO_UNSIGNED, std::move(val));
				c = std::move(val);
				continue;
			}
		}
		if (c->type == AST_WIRETYPE && c->str.find("::") == std::string::npos) {
			if (AstNode *td = find_typedef_child(intf_ast, c->str)) {
				// a compilation-unit typedef is in the module too
				if (find_typedef_child(module_ast, c->str))
					continue;
				std::string nn = intfname + "." + c->str.substr(1);
				if (!find_typedef_child(module_ast, nn)) {
					auto copy = td->clone();
					copy->str = nn;
					if (!qualify_intf_types(design, copy.get(), intf_ast, intfname, module_ast, depth + 1))
						return false;
					copy_intf_enums(copy.get(), intf_ast, intfname, module_ast);
					module_ast->children.push_back(std::move(copy));
				}
				c->str = nn;
				continue;
			}
			bool found = false;
			for (auto &imp : intf_ast->children) {
				if (imp->type != AST_IMPORT || !design)
					continue;
				std::string qn = imp->str + "::" + c->str.substr(1);
				for (auto &pk : design->verilog_packages)
					if (pk->str == imp->str && (find_typedef_child(pk.get(), c->str) || find_typedef_child(pk.get(), qn)))
						found = true;
				if (found) {
					c->str = qn;
					break;
				}
			}
			if (!found && !find_typedef_child(module_ast, c->str))
				return false;
			continue;
		}
		if (!qualify_intf_types(design, c.get(), intf_ast, intfname, module_ast, depth + 1))
			return false;
	}
	return true;
}

static std::unique_ptr<AstNode> intf_member_wire(AstNode *module_ast, RTLIL::Module *intfmodule, RTLIL::Wire *w, const std::string &intfname)
{
	auto loc = module_ast->location;
	AstModule *am = dynamic_cast<AstModule*>(intfmodule);
	if (am && am->ast && w->has_attribute(ID::wiretype)) {
		for (auto &c : am->ast->children) {
			if ((c->type == AST_STRUCT || c->type == AST_UNION) && c->str == w->name.str()) {
				// fe148: an inline anonymous struct/union member
				// (`struct packed {...} s;') becomes a typedef of the
				// module, `<intfname>.$anon$<member>', and the member a
				// wire of that type
				std::string tn = intfname + ".$anon$" + w->name.unescape();
				if (!find_typedef_child(module_ast, tn)) {
					auto type = c->clone();
					type->str.clear();
					auto td = std::make_unique<AstNode>(c->location, AST_TYPEDEF, std::move(type));
					td->str = tn;
					size_t before = module_ast->children.size();
					if (!qualify_intf_types(intfmodule->design, td.get(), am->ast.get(), intfname, module_ast, 0)) {
						module_ast->children.resize(before);
						break;
					}
					module_ast->children.push_back(std::move(td));
				}
				auto wt = std::make_unique<AstNode>(c->location, AST_WIRETYPE);
				wt->str = tn;
				auto wire = std::make_unique<AstNode>(c->location, AST_WIRE, std::move(wt));
				wire->is_logic = true;
				wire->is_custom_type = true;
				wire->str = intfname + "." + w->name.unescape();
				return wire;
			}
			if (c->type != AST_WIRE || c->str != w->name.str())
				continue;
			if (GetSize(c->children) != 1 || c->children[0]->type != AST_WIRETYPE)
				break;
			auto wire = c->clone();
			size_t before = module_ast->children.size();
			if (!qualify_intf_types(intfmodule->design, wire.get(), am->ast.get(), intfname, module_ast, 0)) {
				// a type the module cannot name: keep the plain vector
				module_ast->children.resize(before);
				break;
			}
			wire->str = intfname + "." + w->name.unescape();
			wire->is_input = wire->is_output = false;
			wire->port_id = 0;
			return wire;
		}
	}
	return std::make_unique<AstNode>(loc, AST_WIRE, std::make_unique<AstNode>(loc, AST_RANGE, AstNode::mkconst_int(loc, w->width -1, true), AstNode::mkconst_int(loc, 0, true)));
}

// fe150: an unpacked-array member of an interface (`logic [7:0] a [2];') is
// split by mem2reg into the element wires `a[0]', `a[1]' (simplify forces
// it in an interface and marks each element with sv_intf_mem).  The module
// using the interface sees it as a memory again, `<intfname>.a', which its
// own mem2reg splits into `<intfname>.a[0]', ...: the element wires that
// hierarchy connects by name, while `r.a[i]' still reads as an array.
// Returns nullptr for an element of a memory already declared.
static std::unique_ptr<AstNode> intf_member_memory(AstNode *module_ast, RTLIL::Wire *w, const std::string &intfname, pool<std::string> &done, std::string &origname)
{
	std::string memname = w->get_string_attribute(ID(sv_intf_mem));
	origname = RTLIL::unescape_id(memname);
	if (!done.insert(memname).second)
		return nullptr;
	auto loc = module_ast->location;
	int lo = w->start_offset, hi = w->start_offset + w->width - 1;
	auto data = w->upto ? std::make_unique<AstNode>(loc, AST_RANGE, AstNode::mkconst_int(loc, lo, true), AstNode::mkconst_int(loc, hi, true))
			: std::make_unique<AstNode>(loc, AST_RANGE, AstNode::mkconst_int(loc, hi, true), AstNode::mkconst_int(loc, lo, true));
	auto elems = std::make_unique<AstNode>(loc, AST_RANGE,
			AstNode::mkconst_int(loc, w->attributes.at(ID(sv_intf_mem_left)).as_int(true), true),
			AstNode::mkconst_int(loc, w->attributes.at(ID(sv_intf_mem_right)).as_int(true), true));
	auto mem = std::make_unique<AstNode>(loc, AST_MEMORY, std::move(data), std::move(elems));
	mem->str = intfname + "." + origname;
	mem->is_logic = true;
	mem->is_signed = w->is_signed;
	mem->set_attribute(ID(sv_intf_mem), AstNode::mkconst_int(loc, 1, false));
	return mem;
}

static bool is_intf_mem_element(RTLIL::Wire *w)
{
	return w->has_attribute(ID(sv_intf_mem)) && w->has_attribute(ID(sv_intf_mem_left)) && w->has_attribute(ID(sv_intf_mem_right));
}

// fe174: a clocking event's terms (`p\\clk,a\\rst_n') named through an
// interface port or instance `intfname'
static std::string clockvar_event_through(const std::string &ev, const std::string &intfname)
{
	std::string out;
	for (auto &t : split_tokens(ev, ",")) {
		if (t.size() < 3 || t[1] != '\\')
			continue;
		out += (out.empty() ? "" : ",") + t.substr(0, 1) + intfname + "." + t.substr(2);
	}
	return out;
}

// fe174: the clocking blocks a port exposes (every one without a modport,
// else the modport's `clocking cb' items): their clockvars become alias
// wires of the module, `intf.cb.x' = `intf.x', with x and the event's
// signals as input members.  Built here rather than taken from the
// interface's own alias wires, which drive nothing for a top module's
// interface port (whose interface instance is never connected, h22 A7).
static void explode_clocking_vars(AstNode *module_ast, RTLIL::Module *intfmodule, const std::string &intfname, AstNode *modport)
{
	std::vector<std::string> blocks;
	if (modport == NULL) {
		for (auto &a : intfmodule->attributes)
			if (a.first.begins_with("\\sv_clocking$"))
				blocks.push_back(a.first.str().substr(13));
	} else {
		for (auto &ch : modport->children)
			if (ch->type == AST_MODPORTMEMBER && ch->get_bool_attribute(ID(sv_modport_clocking)))
				blocks.push_back(ch->str.substr(1));
	}
	auto loc = module_ast->location;
	auto find = [&](const std::string &name) -> AstNode * {
		for (auto &c : module_ast->children)
			if ((c->type == AST_WIRE || c->type == AST_MEMORY) && c->str == name)
				return c.get();
		return nullptr;
	};
	auto member = [&](const std::string &sig) -> AstNode * {
		std::string name = intfname + "." + sig;
		if (AstNode *n = find(name))
			return n;
		RTLIL::Wire *w = intfmodule->wire("\\" + sig);
		if (!w)
			return nullptr;
		auto wire = intf_member_wire(module_ast, intfmodule, w, intfname);
		wire->str = name;
		wire->is_input = true;
		wire->is_output = false;
		module_ast->children.push_back(std::move(wire));
		return module_ast->children.back().get();
	};
	for (auto &cb : blocks) {
		RTLIL::IdString attr("\\sv_clocking$" + cb);
		if (!intfmodule->attributes.count(attr))
			continue;
		std::string desc = intfmodule->attributes.at(attr).decode_string();
		size_t semi = desc.find(";vars=");
		if (desc.compare(0, 3, "ev=") != 0 || semi == std::string::npos)
			continue;
		std::string ev = desc.substr(3, semi - 3);
		for (auto &t : split_tokens(ev, ","))
			if (t.size() > 2)
				member(t.substr(2));
		std::string ev_here = clockvar_event_through(ev, intfname);
		for (auto &x : split_tokens(desc.substr(semi + 6), ",")) {
			std::string alias = intfname + "." + cb + "." + x;
			if (find(alias))
				continue;
			AstNode *base = member(x);
			if (!base)
				continue;
			auto w = base->clone();
			w->str = alias;
			w->is_input = w->is_output = false;
			w->port_id = 0;
			w->set_attribute(ID(sv_clockvar), AstNode::mkconst_str(loc, ev_here));
			auto lhs = std::make_unique<AstNode>(loc, AST_IDENTIFIER);
			lhs->str = alias;
			auto rhs = std::make_unique<AstNode>(loc, AST_IDENTIFIER);
			rhs->str = base->str;
			auto as = std::make_unique<AstNode>(loc, AST_ASSIGN, std::move(lhs), std::move(rhs));
			as->set_attribute(ID(sv_clockvar_alias), AstNode::mkconst_int(loc, 1, false));
			module_ast->children.push_back(std::move(w));
			module_ast->children.push_back(std::move(as));
		}
	}
}

void AST::explode_interface_port(AstNode *module_ast, RTLIL::Module * intfmodule, std::string intfname, AstNode *modport)
{
	pool<std::string> mems_done;
	for (auto w : intfmodule->wires()){
		// fe174: an interface's own clockvar aliases are rebuilt below
		if (w->has_attribute(ID(sv_clockvar)))
			continue;
		std::string origname = w->name.unescape();
		std::unique_ptr<AstNode> wire;
		if (is_intf_mem_element(w)) {
			wire = intf_member_memory(module_ast, w, intfname, mems_done, origname);
			if (!wire)
				continue;
		} else
			wire = intf_member_wire(module_ast, intfmodule, w, intfname);
		std::string newname = intfname + "." + origname;
		wire->str = newname;
		if (modport != NULL) {
			bool found_in_modport = false;
			// Search for the current wire in the wire list for the current modport
			for (auto &ch : modport->children) {
				if (ch->type == AST_MODPORTMEMBER) {
					std::string compare_name = "\\" + origname;
					if (ch->str == compare_name) { // Found signal. The modport decides whether it is input or output
						found_in_modport = true;
						wire->is_input = ch->is_input;
						wire->is_output = ch->is_output;
						break;
					}
				}
			}
			if (found_in_modport) {
				module_ast->children.push_back(std::move(wire));
			}
		}
		else { // If no modport, set inout
			wire->is_input = true;
			wire->is_output = true;
			module_ast->children.push_back(std::move(wire));
		}
	}
	explode_clocking_vars(module_ast, intfmodule, intfname, modport);
}

// fe146: since fe145, `.*' derives a cell with an interface port only with
// its interfaces, so the plain derived name a parent waits for (the
// reprocess_after of lookup_cell_module, which `.*' needs to see unpacked
// ports) may never appear.
const RTLIL::Module *AST_INTERNAL::module_or_interface_variant(const RTLIL::Design *design, const std::string &modname)
{
	if (const RTLIL::Module *m = design->module(modname))
		return m;
	std::string prefix = modname + "$interfaces$";
	for (auto &it : design->modules_)
		if (it.first.begins_with(prefix))
			return it.second;
	return nullptr;
}

// A module derived with interfaces was exploded once, and its AST holds the
// members; a rederive from that AST (reprocess_if_necessary, fe143;
// resolve_hierrefs, fe145) has to redo what derive() did after generating
// RTLIL: remove each interface's placeholder port and add the interface
// subcell back, or hierarchy explodes the ports a second time (and `.*`
// looks for a wire named after the placeholder).
static std::vector<std::pair<RTLIL::IdString, RTLIL::IdString>> interface_cells_of(RTLIL::Module *module)
{
	std::vector<std::pair<RTLIL::IdString, RTLIL::IdString>> intf_cells;
	if (module->get_bool_attribute(ID::interfaces_replaced_in_module))
		for (auto c : module->cells())
			if (c->get_bool_attribute(ID::is_interface))
				intf_cells.push_back({c->name, c->type});
	return intf_cells;
}

static void explode_top_interface_ports(RTLIL::Design *design, AstNode *new_ast);
static bool has_top_interface_dummies(RTLIL::Module *module);
static void top_intf_driven_members_as_outputs(RTLIL::Design *design, RTLIL::Module *module);

static void redo_interface_ports(RTLIL::Module *old_module, RTLIL::Module *new_module,
		const std::vector<std::pair<RTLIL::IdString, RTLIL::IdString>> &intf_cells)
{
	bool ports_replaced = false;
	for (auto &intf : intf_cells) {
		RTLIL::Wire *port = new_module->wire(intf.first);
		if (port == nullptr || !port->get_bool_attribute(ID::is_interface))
			continue;
		pool<RTLIL::Wire*> to_remove;
		to_remove.insert(port);
		new_module->remove(to_remove);
		new_module->fixup_ports();
		RTLIL::Cell *subcell = new_module->addCell(intf.first, intf.second);
		subcell->set_bool_attribute(ID::is_interface);
		subcell->set_bool_attribute(ID(sv_intf_port_copy));
		ports_replaced = true;
	}
	if (ports_replaced) {
		new_module->set_bool_attribute(ID::interfaces_replaced_in_module);
		carry_degraded(old_module, new_module);
	}
}

// AstModules may contain cells marked with ID::reprocess_after, which indicates
// that it should be reprocessed once the specified module has been elaborated.
bool AstModule::reprocess_if_necessary(RTLIL::Design *design)
{
	for (const RTLIL::Cell *cell : cells())
	{
		std::string modname = cell->get_string_attribute(ID::reprocess_after);
		if (modname.empty())
			continue;
		if (module_or_interface_variant(design, modname) || design->module("$abstract" + modname)) {
			log("Reprocessing module %s because instantiated module %s has become available.\n",
					name.unescape(), RTLIL::unescape_id(modname));
			loadconfig();
			// A module derived with interfaces was exploded once, and its AST
			// holds the members; what derive() did after generating RTLIL has
			// to be done again, or hierarchy explodes the ports a second time.
			auto intf_cells = interface_cells_of(this);
			RTLIL::Module *old_module = this;
			// fe200: a top's interface ports again (explode_top_interface_ports)
			std::unique_ptr<AstNode> kept_ast, top_ast;
			if (has_top_interface_dummies(this)) {
				kept_ast = ast->clone();
				top_ast = ast->clone();
				explode_top_interface_ports(design, top_ast.get());
			}
			RTLIL::Module *new_module = process_and_replace_module(design, this, top_ast ? top_ast.get() : ast.get(), std::move(kept_ast));
			redo_interface_ports(old_module, new_module, intf_cells);
			top_intf_driven_members_as_outputs(design, new_module);
			return true;
		}
	}
	return false;
}

// a derived module's source name (`$paramod\dut\W=..` and
// `$paramod$<sha1>\dut` are both `\dut`)
static std::string source_module_name(RTLIL::IdString id)
{
	std::string s = id.str();
	if (s.rfind("$paramod", 0) != 0)
		return s;
	size_t b = s.find('\\');
	if (b == std::string::npos)
		return s;
	size_t e = s.find('\\', b + 1);
	return s.substr(b, e == std::string::npos ? std::string::npos : e - b);
}

// the wire a downward path (`u_a.g[0].u_b.sig`) names below `mod`, through
// instance names (generate scopes included) to a non-blackbox module's wire;
// *pending is set when the path stops at an instance whose parameters are
// not derived yet (`mid #(.W(4)) inst`: no `$paramod` module this round, or
// only the underived base), so the answer may change in a later round
// fe166: a reference that ends in a member of a packed struct / union wire
// (`u_lsu.req_port_o.kill_req`): the instance's wire, and where in it
struct HierrefMember { std::string path; int offset = 0, width = 0; bool is_signed = false;
	std::vector<std::tuple<int, int, bool>> dims; };
typedef std::vector<std::tuple<int, int, bool>> PackedDims;

// the wire part of a member reference `base.m' / `base[k].m' (fe178: an
// element's member path starts at its index, with no separating dot)
static std::string hierref_member_base(const std::string &full, const HierrefMember &m)
{
	std::string base = full.substr(0, full.size() - m.path.size());
	if (!base.empty() && base.back() == '.')
		base.pop_back();
	return base;
}

// fe171: the packed dimensions of a wire of an AST module (an element
// `rf[3]' of a memory kept as registers: the memory's)
static PackedDims wire_packed_dims(RTLIL::Wire *w)
{
	// fe192b: a one-dimensional wire not declared [N-1:0] (`[0:3]',
	// `[7:4]'): its range; a reference declared [N-1:0] read it
	// mirrored or shifted through a bit select
	auto own_range = [w]() {
		PackedDims d;
		if (w && (w->start_offset != 0 || w->upto))
			d.emplace_back(w->start_offset, w->width, w->upto);
		return d;
	};
	auto am = w ? dynamic_cast<AST::AstModule*>(w->module) : nullptr;
	if (!am)
		return own_range();
	std::string n = w->name.str();
	auto it = am->packed_dims.find(n);
	if (it == am->packed_dims.end() && !n.empty() && n.back() == ']' && n.rfind('[') != std::string::npos)
		it = am->packed_dims.find(n.substr(0, n.rfind('[')));
	return it == am->packed_dims.end() ? own_range() : it->second;
}

// fe169: `inst...name' naming an enum item or a parameter of the module the
// path ends in (not a wire): its value
static bool walk_hierref_const(RTLIL::Design *design, RTLIL::Module *mod, std::string rest, RTLIL::Const &value, bool &is_signed,
		bool local = false, PackedDims *dims = nullptr)
{
	for (int depth = 0; depth < 64 && mod; depth++) {
		RTLIL::Cell *cell = nullptr;
		size_t cut = std::string::npos;
		for (size_t dot = rest.find('.'); dot != std::string::npos; dot = rest.find('.', dot + 1))
			if (RTLIL::Cell *c = mod->cell(RTLIL::escape_id(rest.substr(0, dot))))
				cell = c, cut = dot;
		if (!cell) {
			if ((depth == 0 && !local) || rest.find('.') != std::string::npos || mod->wire(RTLIL::escape_id(rest)))
				return false;
			auto am = dynamic_cast<AST::AstModule*>(mod);
			if (!am)
				return false;
			std::string id = RTLIL::escape_id(rest);
			auto e = am->enum_items.find(id);
			if (e != am->enum_items.end()) {
				value = e->second.first, is_signed = e->second.second;
				return true;
			}
			auto p = am->folded_params.find(id);
			if (p != am->folded_params.end() && p->second && p->second->type == AST_CONSTANT) {
				value = p->second->bitsAsConst(), is_signed = p->second->is_signed;
				if (dims) {
					auto d = am->packed_dims.find(id);
					*dims = d == am->packed_dims.end() ? PackedDims() : d->second;
				}
				return true;
			}
			return false;
		}
		RTLIL::Module *sub = design->module(cell->type);
		if (!sub || sub->get_blackbox_attribute() || cell->type.str().rfind("$paramod", 0) != 0 && !cell->parameters.empty())
			return false;
		rest = rest.substr(cut + 1);
		mod = sub;
	}
	return false;
}

// `wire.member[.member]' of a packed struct / union wire of `mod'
static RTLIL::Wire *find_struct_member(RTLIL::Module *mod, const std::string &rest, HierrefMember *member)
{
	auto am = dynamic_cast<AST::AstModule*>(mod);
	if (!am)
		return nullptr;
	// fe178: `w[k].m' -- member m of element k of a wire that is a packed
	// array of a struct type (caliptra kv's `output kv_rd_resp_t
	// [KV_NUM_READ-1:0] kv_rd_resp', read by a bound checker as
	// `kv.kv_rd_resp[0].error'): element k's slice, then m's offset in it
	{
		size_t lb = rest.find('['), rb = rest.find(']');
		if (lb != std::string::npos && rb != std::string::npos && rb > lb + 1 && rb + 1 < rest.size() &&
				rest[rb + 1] == '.' && rest.find('.') > lb) {
			std::string wn = RTLIL::escape_id(rest.substr(0, lb)), ks = rest.substr(lb + 1, rb - lb - 1);
			std::string inner = rest.substr(rb + 2);
			auto it = am->struct_elem_members.find(wn);
			auto ad = am->packed_dims.find(wn);
			RTLIL::Wire *w = mod->wire(wn);
			if (it != am->struct_elem_members.end() && ad != am->packed_dims.end() && w && !ad->second.empty() &&
					ks.find_first_not_of("0123456789") == std::string::npos && ks.size() <= 9) {
				int k = atoi(ks.c_str());
				int lsb = std::get<0>(ad->second[0]), n = std::get<1>(ad->second[0]);
				bool swapped = std::get<2>(ad->second[0]);
				int pos = swapped ? lsb + n - 1 - k : k - lsb;
				int ew = n > 0 && w->width % n == 0 ? w->width / n : 0;
				if (pos >= 0 && pos < n && ew > 0)
					for (auto &e : it->second)
						if (std::get<0>(e) == inner && std::get<1>(e) + std::get<2>(e) <= ew) {
							member->path = rest.substr(lb);
							member->offset = pos * ew + std::get<1>(e);
							member->width = std::get<2>(e);
							member->is_signed = std::get<3>(e);
							member->dims = PackedDims();
							return w;
						}
			}
		}
	}
	for (size_t dot = rest.find('.'); dot != std::string::npos; dot = rest.find('.', dot + 1)) {
		auto it = am->struct_members.find(RTLIL::escape_id(rest.substr(0, dot)));
		RTLIL::Wire *w = mod->wire(RTLIL::escape_id(rest.substr(0, dot)));
		if (it == am->struct_members.end() || !w)
			continue;
		for (auto &e : it->second)
			if (std::get<0>(e) == rest.substr(dot + 1) && std::get<1>(e) + std::get<2>(e) <= w->width) {
				member->path = std::get<0>(e);
				member->offset = std::get<1>(e);
				member->width = std::get<2>(e);
				member->is_signed = std::get<3>(e);
				auto d = am->packed_dims.find(RTLIL::escape_id(rest.substr(0, dot)) + "." + member->path);
				member->dims = d == am->packed_dims.end() ? PackedDims() : d->second;
				return w;
			}
		// fe172: `arr[k].m' -- member m of element k of a member that
		// is a packed array of a struct type (`mreg_t [7:0] arr'): the
		// element's slice of the array, then m's offset in an element
		// (the element copies are laid out from the array's lsb)
		std::string mp = rest.substr(dot + 1);
		size_t lb = mp.find('['), rb = mp.find(']');
		if (lb == std::string::npos || rb == std::string::npos || rb < lb || rb + 1 >= mp.size() || mp[rb + 1] != '.' ||
				mp.find('[', rb) != std::string::npos)
			continue;
		std::string an = mp.substr(0, lb), inner = mp.substr(rb + 2), ks = mp.substr(lb + 1, rb - lb - 1);
		if (ks.empty() || ks.find_first_not_of("0123456789") != std::string::npos || ks.size() > 9)
			continue;
		int k = atoi(ks.c_str());
		auto ad = am->packed_dims.find(RTLIL::escape_id(rest.substr(0, dot)) + "." + an);
		if (ad == am->packed_dims.end() || GetSize(ad->second) != 2)
			continue;
		int lsb = std::get<0>(ad->second[0]), n = std::get<1>(ad->second[0]), ew = std::get<1>(ad->second[1]);
		bool swapped = std::get<2>(ad->second[0]);
		int pos = swapped ? lsb + n - 1 - k : k - lsb;
		if (pos < 0 || pos >= n || ew <= 0)
			continue;
		int mo = -1, mw = 0;
		for (auto &e : it->second)
			if (std::get<0>(e) == an)
				mo = std::get<1>(e), mw = std::get<2>(e);
		if (mo < 0 || mw != n * ew)
			continue;
		for (auto &e : it->second)
			if (std::get<0>(e) == an + "." + inner && std::get<1>(e) >= mo && std::get<1>(e) + std::get<2>(e) <= mo + ew) {
				int off = mo + pos * ew + (std::get<1>(e) - mo);
				if (off + std::get<2>(e) > w->width)
					break;
				member->path = mp;
				member->offset = off;
				member->width = std::get<2>(e);
				member->is_signed = std::get<3>(e);
				auto d = am->packed_dims.find(RTLIL::escape_id(rest.substr(0, dot)) + "." + an + "." + inner);
				member->dims = d == am->packed_dims.end() ? PackedDims() : d->second;
				return w;
			}
	}
	return nullptr;
}

static RTLIL::Wire *walk_hierref_down(RTLIL::Design *design, RTLIL::Module *mod, std::string rest, bool *pending = nullptr,
		HierrefMember *member = nullptr, RTLIL::Module **owner = nullptr, std::string *local = nullptr)
{
	if (owner)
		*owner = nullptr;
	for (int depth = 0; depth < 64 && mod; depth++) {
		// the longest instance-name prefix of the remaining path
		RTLIL::Cell *cell = nullptr;
		size_t cut = std::string::npos;
		for (size_t dot = rest.find('.'); dot != std::string::npos; dot = rest.find('.', dot + 1))
			if (RTLIL::Cell *c = mod->cell(RTLIL::escape_id(rest.substr(0, dot))))
				cell = c, cut = dot;
		if (!cell && member && depth > 0)
			if (RTLIL::Wire *w = find_struct_member(mod, rest, member))
				return w;
		if (!cell) {
			// fe193: the module the path ends in, and the name there
			if (owner && depth > 0)
				*owner = mod, *local = rest;
			return nullptr;
		}
		RTLIL::Module *sub = design->module(cell->type);
		if (pending && cell->type.str().rfind("$paramod", 0) != 0 &&
				((!sub && design->module("$abstract" + cell->type.str())) ||
				(sub && !sub->get_blackbox_attribute() && !cell->parameters.empty()))) {
			*pending = true;
			return nullptr;
		}
		rest = rest.substr(cut + 1);
		if (!sub || sub->get_blackbox_attribute())
			return nullptr;
		if (rest.find('.') == std::string::npos || sub->wire(RTLIL::escape_id(rest))) {
			RTLIL::Wire *w = sub->wire(RTLIL::escape_id(rest));
			if (!w && owner)
				*owner = sub, *local = rest;
			return w;
		}
		mod = sub;
	}
	return nullptr;
}

// fe193: a whole 1-D unpacked array of an instance, which the instance's
// mem2reg split into element wires `<name>[k]' tagged with the declared
// range (sv_mem_left/right).  Every element of the declared range must be
// there, tagged alike, with the same width, signedness and packed
// dimensions (at most one), and not an unresolved reference itself.
struct HierrefArray { int left = 0, right = 0, width = 0; bool is_signed = false; PackedDims dims; };
static bool walk_hierref_array(RTLIL::Design *design, RTLIL::Module *mod, const std::string &path, HierrefArray &a)
{
	RTLIL::Module *owner = nullptr;
	std::string local;
	if (walk_hierref_down(design, mod, path, nullptr, nullptr, &owner, &local) || !owner)
		return false;
	std::string prefix = "\\" + local + "[";
	RTLIL::Wire *e0 = nullptr;
	for (auto w : owner->wires())
		if (w->name.begins_with(prefix) && w->has_attribute(ID(sv_mem_left)) && w->has_attribute(ID(sv_mem_right))) {
			e0 = w;
			break;
		}
	if (!e0) {
		// fe196: a memory of the instance (cv32e40s_cs_registers'
		// pmpncfg_q, read there with a dynamic index): flatten reads each
		// element through a read port at its constant address
		auto am = dynamic_cast<AST::AstModule*>(owner);
		auto mit = owner->memories.find(RTLIL::escape_id(local));
		if (!am || mit == owner->memories.end())
			return false;
		auto sit = am->mem_shapes.find(mit->first.str());
		if (sit == am->mem_shapes.end())
			return false;
		std::tie(a.left, a.right, a.is_signed) = sit->second;
		a.width = mit->second->width, a.dims.clear();
		int lo = std::min(a.left, a.right), hi = std::max(a.left, a.right);
		return lo >= 0 && hi - lo + 1 <= 4096 && lo == mit->second->start_offset && hi - lo + 1 == mit->second->size && a.width > 0;
	}
	a.left = e0->attributes.at(ID(sv_mem_left)).as_int(true);
	a.right = e0->attributes.at(ID(sv_mem_right)).as_int(true);
	a.width = e0->width, a.is_signed = e0->is_signed, a.dims = wire_packed_dims(e0);
	if (a.dims.size() > 1)
		return false;
	int lo = std::min(a.left, a.right), hi = std::max(a.left, a.right);
	if (hi - lo + 1 > 4096)
		return false;
	for (int k = lo; k <= hi; k++) {
		RTLIL::Wire *w = owner->wire(stringf("%s%d]", prefix.c_str(), k));
		if (!w || w->get_bool_attribute(ID(sv_hierref)) || !w->has_attribute(ID(sv_mem_left)) || !w->has_attribute(ID(sv_mem_right)) ||
				w->attributes.at(ID(sv_mem_left)).as_int(true) != a.left || w->attributes.at(ID(sv_mem_right)).as_int(true) != a.right ||
				w->width != a.width || w->is_signed != a.is_signed || wire_packed_dims(w) != a.dims)
			return false;
	}
	return true;
}

// (ignore_inout: an inout cell port is not counted -- a black box whose
// ports have no known direction, e.g. an observer the ladder could not
// read, connects every port as inout)
static bool wire_is_driven(RTLIL::Module *mod, RTLIL::Wire *wire, bool ignore_inout = false)
{
	auto hits = [wire](const RTLIL::SigSpec &sig) {
		for (auto &chunk : sig.chunks())
			if (chunk.wire == wire)
				return true;
		return false;
	};
	for (auto &conn : mod->connections())
		if (hits(conn.first))
			return true;
	for (auto cell : mod->cells())
		for (auto &conn : cell->connections())
			if (cell->output(conn.first) && !(ignore_inout && cell->input(conn.first)) && hits(conn.second))
				return true;
	bool driven = false;
	for (auto &it : mod->processes) {
		std::function<void(RTLIL::CaseRule*)> walk = [&](RTLIL::CaseRule *cs) {
			for (auto &act : cs->actions)
				driven |= hits(act.first);
			for (auto sw : cs->switches)
				for (auto c : sw->cases)
					walk(c);
		};
		walk(&it.second->root_case);
		for (auto sync : it.second->syncs)
			for (auto &act : sync->actions)
				driven |= hits(act.first);
	}
	return driven;
}

// whether the parents seen this round may not be the final ones: a module in
// use instantiates one with parameters not yet derived into a `$paramod`
// module, or one is no longer instantiated at all
static bool pending_parent_derivation(RTLIL::Design *design, const std::vector<std::pair<RTLIL::Module*, RTLIL::Cell*>> &parents,
		const pool<RTLIL::Module*> *used_modules)
{
	pool<RTLIL::IdString> names, instantiated;
	for (auto &pc : parents)
		names.insert(pc.first->name);
	for (auto mod : design->modules())
		for (auto c : mod->cells())
			if (names.count(c->type))
				instantiated.insert(c->type);
	// a parent no longer instantiated (this round derived its instances
	// into a `$paramod` module that the round's used set does not hold yet)
	for (auto &pc : parents)
		if (!instantiated.count(pc.first->name) && !pc.first->get_bool_attribute(ID::top) &&
				!pc.first->get_bool_attribute(ID::initial_top))
			return true;
	for (auto mod : design->modules()) {
		if (used_modules && !used_modules->count(mod))
			continue;
		for (auto c : mod->cells())
			if (names.count(c->type) && !c->parameters.empty() && c->type.str().rfind("$paramod", 0) != 0)
				return true;
	}
	return false;
}

// Downward hierarchical references (`u_ctrl.state_q`): the Verilog frontend
// makes an implicit one-bit wire for each (sv_hierref + hierconn), which
// flatten joins to the instance's wire.  A wider (or signed) target cannot
// be joined: every read was already sized, and constant comparisons folded,
// at width 1.  Once the module's instances are derived, the targets are
// known: rederive the module from its AST with each resolved reference
// declared at the target's width (as expand_interfaces does for interface
// members), still marked for flatten's join.  Paths go through instance
// names (generate scopes included: `g[0].u_l.err_o`) down to a wire; a
// reference to a memory, a blackbox or a missing name stays implicit.
//
// Upward references (IEEE 1800-2017 23.8; a checker bound into its target,
// `bind sha512_core fv_m u_fv(..)` reading `sha512_core.zeroize`): when the
// first component is not an instance here but is the module name of every
// module instantiating this one, the rest is looked up from that parent.
// Such a read becomes an input port of the target's width, connected in
// each parent to the target (or, for a path that goes on down, to a
// downward reference there, which flatten then joins).  A reference this
// module drives, or one that does not resolve the same way in every parent,
// stays implicit.
// fe190: IEEE 1800-2017 23.8 upward name resolution by instance name,
// any number of levels: on every chain of instantiating modules above
// `mod' (modules in use only), the nearest one that has an instance named
// `head' holds the target `path' (`core_i.data_req_o' read by a checker
// bound three levels below the cv32e40s wrapper, which holds core_i).
// 1: found on every chain with the same width, signedness and packed
// dims; 0: not (a chain reaches a top without it, or the chains disagree);
// -1: an instantiating module or an instance on a path is still to be
// derived (come back next round).
// fe192: or a member of a packed struct / union wire there
// (`wb_stage_i.ex_wb_pipe_i.instr.bus_resp.rdata', cv32e40s sleep_unit_sva):
// `member' says which (path, offset, width), `base_width' the wire's width;
// every chain must give the same wire and member.
static int resolve_upward_by_instance(RTLIL::Design *design, RTLIL::Module *mod, RTLIL::IdString head, const std::string &path,
		const pool<RTLIL::Module*> *used_modules, int &width, bool &is_signed, PackedDims &dims,
		HierrefMember &member, int &base_width, HierrefArray *arr = nullptr)
{
	// fe195: with arr, the whole unpacked array `path' (walk_hierref_array)
	// in each scope holding `head', declared alike on every chain
	width = -1, is_signed = false;
	dims.clear();
	member = HierrefMember(), base_width = 0;
	bool first = true;
	auto base_name = [](RTLIL::Module *m) {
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
	};
	std::string head_s = head.unescape();
	std::function<int(RTLIL::Module*, int)> up = [&](RTLIL::Module *m, int depth) -> int {
		if (depth > 32)
			return 0;
		// a scope whose module name is the head: an upward reference by
		// module name (23.8), not to an instance further up
		if (base_name(m) == head_s)
			return 0;
		std::vector<std::pair<RTLIL::Module*, RTLIL::Cell*>> parents;
		for (auto pm : design->modules()) {
			if (pm->get_bool_attribute(ID::to_delete))
				continue;
			if (used_modules && !used_modules->count(pm))
				continue;
			for (auto c : pm->cells())
				if (c->type == m->name)
					parents.push_back({pm, c});
		}
		if (parents.empty())
			// a derived module (`$paramod...') is never a top: one no
			// longer instantiated waits for its parent's re-derivation
			// (a parent rederived for its own references this round
			// instantiates the underived module until hierarchy runs)
			return m->name.begins_with("$") && !m->get_bool_attribute(ID::top) && !m->get_bool_attribute(ID::initial_top) ? -1
					: 0; // else a top without `head' above
		if (pending_parent_derivation(design, parents, used_modules))
			return -1;
		pool<RTLIL::Module*> seen;
		for (auto &pc : parents) {
			RTLIL::Module *pm = pc.first;
			if (!seen.insert(pm).second)
				continue;
			if (!pm->cell(head)) {
				int r = up(pm, depth + 1);
				if (r <= 0)
					return r;
				continue;
			}
			bool pending = false;
			RTLIL::Wire *t = walk_hierref_down(design, pm, path, &pending);
			if (pending)
				return -1;
			if (arr) {
				HierrefArray a;
				if (t || !walk_hierref_array(design, pm, path, a))
					return 0;
				if (!first && (a.left != arr->left || a.right != arr->right || a.width != width ||
						a.is_signed != is_signed || a.dims != dims))
					return 0;
				*arr = a;
				width = a.width, is_signed = a.is_signed, dims = a.dims;
				first = false;
				continue;
			}
			if (!t) {
				HierrefMember m;
				t = walk_hierref_down(design, pm, path, nullptr, &m);
				if (!t || t->get_bool_attribute(ID(sv_hierref)))
					return 0;
				if (!first && (member.width == 0 || m.path != member.path || m.offset != member.offset ||
						t->width != base_width || m.dims != dims || m.is_signed != is_signed))
					return 0;
				member = m, base_width = t->width;
				width = m.width, is_signed = m.is_signed, dims = m.dims;
				first = false;
				continue;
			}
			if (t->get_bool_attribute(ID(sv_hierref)))
				return 0;
			PackedDims td = wire_packed_dims(t);
			if (!first && (member.width != 0 || t->width != width || t->is_signed != is_signed || td != dims))
				return 0;
			width = t->width, is_signed = t->is_signed, dims = td;
			first = false;
		}
		return 1;
	};
	int r = up(mod, 0);
	return r > 0 && width >= 1 ? 1 : r < 0 ? -1 : 0;
}

bool AstModule::resolve_hierrefs(RTLIL::Design *design, const pool<RTLIL::Module*> *used_modules)
{
	if (get_bool_attribute(ID(sv_hierrefs_resolved)))
		return false;
	struct Target { std::string name; int width; bool is_signed; std::string up_rest; std::string member_base = std::string(); int member_offset = -1;
		int up_offset = -1, up_base_width = 0; bool is_const = false; RTLIL::Const value = RTLIL::Const(); PackedDims dims = PackedDims(); bool pending_join = false;
		std::string slice_of = std::string(); int slice_offset = -1, slice_base_width = 0;
		bool is_mem = false; int mem_left = 0, mem_right = 0; bool down_join = false; };
	std::vector<Target> targets;
	bool any_wide = false, any_up = false, any_member = false;
	auto mark_members = [&](RTLIL::Module *m) {
		for (auto &t : targets)
			if (t.member_offset >= 0)
				if (RTLIL::Wire *w = m->wire(t.name)) {
					w->set_string_attribute(ID(sv_hierref_base), t.member_base);
					w->attributes[ID(sv_hierref_offset)] = RTLIL::Const(t.member_offset);
					w->set_bool_attribute(ID::hierconn);
					log("Hierarchical reference %s.%s resolved to bits %d+:%d of %s.\n",
							log_id(m->name), log_id(t.name), t.member_offset, t.width, t.member_base.c_str());
				}
	};
	std::vector<std::pair<RTLIL::Module*, RTLIL::Cell*>> parents;
	bool parents_known = false;
	for (auto wire : wires()) {
		if (!wire->get_bool_attribute(ID(sv_hierref)) || wire->port_id)
			continue;
		std::string path = wire->name.str().substr(1);
		bool pending = false;
		RTLIL::Wire *target = walk_hierref_down(design, this, path, &pending);
		// an instance on the path is still to be derived: come back in the
		// next round (rederiving now would mark the module resolved and
		// drop this reference for good)
		if (pending)
			return false;
		// a target that is itself an unresolved reference in the child
		if (target && !target->get_bool_attribute(ID(sv_hierref))) {
			targets.push_back({wire->name.str(), target->width, target->is_signed, std::string()});
			targets.back().dims = wire_packed_dims(target);
			targets.back().down_join = true;
			if (target->width != 1 || target->is_signed || !targets.back().dims.empty())
				any_wide = true;
			continue;
		}
		if (target)
			continue;
		// fe166: a member of a packed struct / union wire of the instance:
		// declared at the member's width and tagged with the instance's
		// wire and the member's offset, which flatten connects (a member
		// written here stays implicit)
		{
			HierrefMember mr;
			RTLIL::Wire *bw = walk_hierref_down(design, this, path, nullptr, &mr);
			if (bw && !bw->get_bool_attribute(ID(sv_hierref)) && !wire_is_driven(this, wire, true)) {
				std::string base = hierref_member_base(path, mr);
				targets.push_back({wire->name.str(), mr.width, mr.is_signed, std::string(), base, mr.offset});
				targets.back().dims = mr.dims;
				targets.back().down_join = true;
				if (mr.width != 1 || mr.is_signed || !mr.dims.empty())
					any_wide = true;
				any_member = true;
				continue;
			}
			RTLIL::Const cv;
			bool cs = false;
			PackedDims cd;
			if (!bw && !wire_is_driven(this, wire, true) && walk_hierref_const(design, this, path, cv, cs, false, &cd)) {
				Target t{wire->name.str(), GetSize(cv), cs, std::string()};
				t.is_const = true, t.value = cv, t.dims = cd;
				targets.push_back(t);
				any_wide = true;
				continue;
			}
		}
		// fe193: the whole unpacked array (`.p(core_i.regs_i.cfg_q)'):
		// declared here as a memory of the same ranges, split by mem2reg,
		// whose element wires flatten joins by name; a whole-array read or
		// connection is then laid out as for a local array (fe132).  Read
		// also with constant indices, or written, it stays implicit.
		if (!wire->has_attribute(ID(sv_hierref_idx)) && !wire_is_driven(this, wire, true)) {
			HierrefArray ha;
			if (walk_hierref_array(design, this, path, ha)) {
				Target t{wire->name.str(), ha.width, ha.is_signed, std::string()};
				t.is_mem = true, t.mem_left = ha.left, t.mem_right = ha.right, t.dims = ha.dims;
				targets.push_back(t);
				any_wide = true;
				continue;
			}
		}
		// no wire of that name: an unpacked array the child keeps as one
		// register per element (mem2reg's `rf[3]`), read here with constant
		// indices (genrtlil recorded them): resolve each element
		if (wire->has_attribute(ID(sv_hierref_idx))) {
			bool any_elem = false;
			for (auto &idx : split_tokens(wire->get_string_attribute(ID(sv_hierref_idx)), ",")) {
				std::string ename = stringf("%s[%s]", path.c_str(), idx.c_str());
				RTLIL::Wire *et = walk_hierref_down(design, this, ename);
				if (!et || et->get_bool_attribute(ID(sv_hierref)))
					continue;
				targets.push_back({"\\" + ename, et->width, et->is_signed, std::string()});
				targets.back().dims = wire_packed_dims(et);
				targets.back().down_join = true;
				any_wide = any_elem = true;
			}
			if (any_elem)
				continue;
		}
		// upward: `<parent module name>.<rest>`
		size_t dot = path.find('.');
		if (dot == std::string::npos || cell(RTLIL::escape_id(path.substr(0, dot))))
			continue;
		std::string head = RTLIL::escape_id(path.substr(0, dot)), rest = path.substr(dot + 1);
		if (!parents_known) {
			bool replaced_parent = false;
			for (auto mod : design->modules()) {
				// fe177b: a parent being replaced this round (the old copy
				// process_and_replace_module renamed `<name>_before_...' and
				// marked to_delete; caliptra's kv, replaced to expand its
				// bound keyvault_cov_if instance in the round in which the
				// bound keyvault_cov_props resolves) is no parent: matching
				// against it failed every upward reference, and the module
				// was then marked resolved for good.  Come back next round
				// (the replacement is in use then).
				if (mod->get_bool_attribute(ID::to_delete)) {
					for (auto c : mod->cells())
						if (c->type == name)
							replaced_parent = true;
					continue;
				}
				// only modules in use (the undervived base of a
				// parametric target also holds the bound instance)
				if (used_modules && !used_modules->count(mod))
					continue;
				for (auto c : mod->cells())
					if (c->type == name)
						parents.push_back({mod, c});
			}
			if (replaced_parent)
				return false;
			parents_known = true;
		}
		if (parents.empty() || wire_is_driven(this, wire))
			continue;
		// a parent still awaiting its derivation (`dut #(.W(3)) u_dut` not
		// yet turned into `$paramod\dut\W=..` this round): its width may
		// not be the one used; come back in the next round
		if (pending_parent_derivation(design, parents, used_modules))
			return false;
		// the same wire below every parent: 1 (width, signedness set), 0
		// (no), -1 (an instance on the path still to be derived)
		// fe166/168: or a member of a packed struct / union wire there
		// (`tb.alert_tx_out.alert_p'): up_member says where (the same
		// wire and offset below every parent)
		HierrefMember up_member;
		int up_base_width = 0;
		bool up_const = false;
		RTLIL::Const up_value;
		// fe170: `head' names an instance in each parent scope instead of
		// the parent module (IEEE 1800-2017 23.8: `i_sender.state_q' in a
		// checker bound into the module that holds `i_sender')
		bool by_inst = false;
		PackedDims up_dims;
		auto resolve_up = [&](const std::string &r, int &width, bool &is_signed) -> int {
			width = -1, is_signed = false;
			up_dims.clear();
			up_member = HierrefMember(), up_base_width = 0;
			up_const = false, up_value = RTLIL::Const();
			bool first = true;
			for (auto &pc : parents) {
				RTLIL::Module *parent = pc.first;
				if (by_inst ? !parent->cell(head) : source_module_name(parent->name) != head)
					return 0;
				bool pending = false;
				RTLIL::Wire *t = r.find('.') == std::string::npos ? parent->wire(RTLIL::escape_id(r)) :
						walk_hierref_down(design, parent, r, &pending);
				if (pending)
					return -1;
				HierrefMember m;
				// fe169: an enum item or parameter of the parent (or below)
				if (!t) {
					RTLIL::Const cv;
					bool cs = false;
					PackedDims cd;
					if (walk_hierref_const(design, parent, r, cv, cs, true, &cd)) {
						if (!first && (!up_const || cv != up_value || cs != is_signed || cd != up_dims))
							return 0;
						up_dims = cd;
						up_const = true, up_value = cv;
						width = GetSize(cv), is_signed = cs;
						first = false;
						continue;
					}
				}
				if (!t && r.find('.') != std::string::npos) {
					t = find_struct_member(parent, r, &m);
					if (!t)
						t = walk_hierref_down(design, parent, r, nullptr, &m);
					if (!t || t->get_bool_attribute(ID(sv_hierref)))
						return 0;
					if (!first && (up_member.width == 0 || up_const || m.path != up_member.path || m.offset != up_member.offset ||
							t->width != up_base_width || m.dims != up_dims))
						return 0;
					up_dims = m.dims;
					up_member = m, up_base_width = t->width;
					width = m.width, is_signed = m.is_signed;
					first = false;
					continue;
				}
				if (!first && (up_member.width != 0 || up_const))
					return 0;
				if (!t || t->get_bool_attribute(ID(sv_hierref)) || (width >= 0 && (t->width != width || t->is_signed != is_signed)))
					return 0;
				// a downward reference wire already in the parent must agree
				if (r.find('.') != std::string::npos)
					if (RTLIL::Wire *pw = parent->wire(RTLIL::escape_id(r)))
						if (pw->width != t->width) {
							// fe169: the parent's own reference is still implicit (it
							// resolves this round): come back in the next round, since
							// rederiving now (another reference here resolved) would
							// drop this one for good
							if (pw->get_bool_attribute(ID(sv_hierref)) &&
									!parent->get_bool_attribute(ID(sv_hierrefs_resolved)))
								return -1;
							return 0;
						}
				PackedDims td = wire_packed_dims(t);
				if (!first && td != up_dims)
					return 0;
				up_dims = td;
				width = t->width, is_signed = t->is_signed;
				first = false;
			}
			return width >= 1 ? 1 : 0;
		};
		int width;
		bool is_signed;
		int res = resolve_up(rest, width, is_signed);
		if (res < 0)
			return false;
		std::string up_path = rest;
		if (res == 0) {
			bool all_inst = true;
			for (auto &pc : parents)
				if (!pc.first->cell(head))
					all_inst = false;
			if (all_inst) {
				by_inst = true, up_path = path;
				res = resolve_up(path, width, is_signed);
				if (res < 0)
					return false;
			}
		}
		if (res == 0) {
			// fe190: the head is an instance further up (23.8): declared at
			// the target's width, still a reference (sv_hierref, hierconn)
			// that flatten forwards up to the scope holding the head.
			// fe192: also when read with constant indices (`trans_o.memtype[0]'):
			// a wire or member found there is declared whole and the selects
			// apply to it; else the indices name elements (below)
			PackedDims ud;
			HierrefMember um;
			int ubw = 0;
			int r2 = resolve_upward_by_instance(design, this, head, path, used_modules, width, is_signed, ud, um, ubw);
			if (r2 < 0)
				return false;
			if (r2 > 0 && um.width != 0) {
				// fe192: a member there: the wire `base' is the reference
				// (forwarded and joined by flatten like any other), and
				// the member is its slice, assigned here
				std::string base = hierref_member_base(path, um);
				if (base.empty() || base.find('.') == std::string::npos || um.offset < 0 || um.offset + width > ubw)
					continue;
				log("Hierarchical reference %s.%s: `%s' is an instance further up (IEEE 1800-2017 23.8); bits %d+:%d of `%s'.\n",
						log_id(name), log_id(wire->name), log_id(head), um.offset, width, base.c_str());
				Target t{wire->name.str(), width, is_signed, std::string()};
				t.dims = ud;
				t.slice_of = "\\" + base, t.slice_offset = um.offset, t.slice_base_width = ubw;
				targets.push_back(t);
				any_wide = true;
				continue;
			}
			if (r2 > 0) {
				log("Hierarchical reference %s.%s: `%s' is an instance further up (IEEE 1800-2017 23.8).\n",
						log_id(name), log_id(wire->name), log_id(head));
				targets.push_back({wire->name.str(), width, is_signed, std::string()});
				targets.back().dims = ud;
				targets.back().pending_join = true;
				any_wide = true;
				continue;
			}
			// fe195: the whole unpacked array of an instance further up
			// (cv32e40s_wrapper's `bind cv32e40s_id_stage: ...
			// .rf_raddr(core_i.rf_raddr_id)'): declared as a memory as in
			// fe193; flatten forwards its element wires (`core_i.rf_raddr_id[0]')
			// up to the scope holding the head and joins them there by name
			if (r2 == 0 && !wire->has_attribute(ID(sv_hierref_idx)) && !wire_is_driven(this, wire, true)) {
				HierrefArray ha;
				int r3 = resolve_upward_by_instance(design, this, head, path, used_modules, width, is_signed, ud, um, ubw, &ha);
				if (r3 < 0)
					return false;
				if (r3 > 0) {
					log("Hierarchical reference %s.%s: `%s' is an instance further up (IEEE 1800-2017 23.8); an unpacked array [%d:%d].\n",
							log_id(name), log_id(wire->name), log_id(head), ha.left, ha.right);
					Target t{wire->name.str(), ha.width, ha.is_signed, std::string()};
					t.is_mem = true, t.mem_left = ha.left, t.mem_right = ha.right, t.dims = ha.dims;
					targets.push_back(t);
					any_wide = true;
					continue;
				}
			}
		}
		if (res > 0 && up_const) {
			// a constant: declared here with its value, no port
			Target t{wire->name.str(), width, is_signed, std::string()};
			t.is_const = true, t.value = up_value, t.dims = up_dims;
			targets.push_back(t);
			any_wide = true;
			continue;
		}
		if (res > 0) {
			if (up_member.width != 0) {
				// the port reads the member's slice of the wire `base'
				std::string base = hierref_member_base(up_path, up_member);
				Target t{wire->name.str(), width, is_signed, base};
				t.up_offset = up_member.offset, t.up_base_width = up_base_width;
				t.dims = up_dims;
				targets.push_back(t);
			} else {
				targets.push_back({wire->name.str(), width, is_signed, up_path});
				targets.back().dims = up_dims;
			}
			any_up = true;
			continue;
		}
		// an element of the target's unpacked array, kept as one register
		// per element (`sha256.block_reg[3]`, mem2reg), read with constant
		// indices: an input port per element, which genrtlil maps the
		// reads to
		if (wire->has_attribute(ID(sv_hierref_idx)))
			for (auto &idx : split_tokens(wire->get_string_attribute(ID(sv_hierref_idx)), ",")) {
				std::string er = stringf("%s[%s]", up_path.c_str(), idx.c_str());
				res = resolve_up(er, width, is_signed);
				if (res < 0)
					return false;
				if (res == 0)
					continue;
				targets.push_back({stringf("\\%s[%s]", path.c_str(), idx.c_str()), width, is_signed, er});
				targets.back().dims = up_dims;
				any_up = true;
			}
	}
	// fe171: dimensions that do not make up the width (never expected):
	// leave that reference implicit (degraded) rather than flat
	for (auto it = targets.begin(); it != targets.end();) {
		long long prod = 1;
		for (auto &d : it->dims)
			prod *= std::get<1>(d);
		if (!it->dims.empty() && prod != it->width) {
			log_warning("Hierarchical reference %s.%s: packed dimensions do not make up its %d bits; left unresolved.\n",
					log_id(name), log_id(it->name), it->width);
			it = targets.erase(it);
		} else
			++it;
	}
	// fe192: the base wire of each member slice is a reference of its own
	// (one per name; one the module also reads directly is already a
	// target, and must agree in width)
	{
		dict<std::string, int> names;
		for (int i = 0; i < GetSize(targets); i++)
			names[targets[i].name] = i;
		for (auto it = targets.begin(); it != targets.end();) {
			if (it->slice_of.empty()) {
				++it;
				continue;
			}
			auto nt = names.find(it->slice_of);
			if (nt != names.end() && (targets[nt->second].width != it->slice_base_width ||
					!targets[nt->second].pending_join || targets[nt->second].dims.size() > 1)) {
				log_warning("Hierarchical reference %s.%s: its wire `%s' is referenced here differently; left unresolved.\n",
						log_id(name), log_id(it->name), it->slice_of.c_str());
				it = targets.erase(it);
				names.clear();
				for (int i = 0; i < GetSize(targets); i++)
					names[targets[i].name] = i;
				continue;
			}
			++it;
		}
		std::vector<Target> bases;
		for (auto &t : targets)
			if (!t.slice_of.empty() && !names.count(t.slice_of)) {
				Target b{t.slice_of, t.slice_base_width, false, std::string()};
				b.pending_join = true;
				names[b.name] = -1;
				bases.push_back(b);
			}
		for (auto &b : bases)
			targets.push_back(b);
	}
	if (!any_wide && !any_up) {
		if (any_member)
			mark_members(this);
		set_bool_attribute(ID(sv_hierrefs_resolved));
		return false;
	}
	loadconfig();
	auto new_ast = ast->clone();
	auto loc = ast->location;
	int max_port_id = 0;
	for (auto &child : new_ast->children)
		if (child->type == AST_WIRE && child->port_id > max_port_id)
			max_port_id = child->port_id;
	for (auto &t : targets) {
		std::unique_ptr<AstNode> wire;
		if (t.is_mem) {
			// fe193: a memory with the target's element and unpacked
			// ranges; its elements inherit the reference attributes
			std::unique_ptr<AstNode> data;
			if (t.dims.size() == 1) {
				int lsb = std::get<0>(t.dims[0]), msb = std::get<0>(t.dims[0]) + std::get<1>(t.dims[0]) - 1;
				bool swapped = std::get<2>(t.dims[0]);
				data = std::make_unique<AstNode>(loc, AST_RANGE,
						AstNode::mkconst_int(loc, swapped ? lsb : msb, true), AstNode::mkconst_int(loc, swapped ? msb : lsb, true));
			} else
				data = std::make_unique<AstNode>(loc, AST_RANGE, AstNode::mkconst_int(loc, t.width - 1, true), AstNode::mkconst_int(loc, 0, true));
			auto mem = std::make_unique<AstNode>(loc, AST_MEMORY, std::move(data), std::make_unique<AstNode>(loc, AST_RANGE,
					AstNode::mkconst_int(loc, t.mem_left, true), AstNode::mkconst_int(loc, t.mem_right, true)));
			mem->str = t.name;
			mem->is_logic = true;
			mem->is_signed = t.is_signed;
			mem->set_attribute(ID::mem2reg, AstNode::mkconst_int(loc, 1, false));
			mem->set_attribute(ID::hierconn, AstNode::mkconst_int(loc, 1, false));
			mem->set_attribute(ID(sv_hierref), AstNode::mkconst_int(loc, 1, false));
			log("Hierarchical reference %s.%s resolved to an unpacked array [%d:%d] of %d%s bits; rederiving the module.\n",
					log_id(name), log_id(t.name), t.mem_left, t.mem_right, t.width, t.is_signed ? " signed" : "");
			new_ast->children.push_back(std::move(mem));
			continue;
		}
		if (t.dims.size() > 1) {
			// declared with the target's packed dimensions
			auto mr = std::make_unique<AstNode>(loc, AST_MULTIRANGE);
			for (auto &d : t.dims) {
				int lsb = std::get<0>(d), msb = std::get<0>(d) + std::get<1>(d) - 1;
				bool swapped = std::get<2>(d);
				mr->children.push_back(std::make_unique<AstNode>(loc, AST_RANGE,
						AstNode::mkconst_int(loc, swapped ? lsb : msb, true), AstNode::mkconst_int(loc, swapped ? msb : lsb, true)));
			}
			wire = std::make_unique<AstNode>(loc, AST_WIRE, std::move(mr));
		} else if (t.dims.size() == 1) {
			// fe192b: the target's own range (`[0:3]', `[7:4]')
			int lsb = std::get<0>(t.dims[0]), msb = std::get<0>(t.dims[0]) + std::get<1>(t.dims[0]) - 1;
			bool swapped = std::get<2>(t.dims[0]);
			wire = std::make_unique<AstNode>(loc, AST_WIRE, std::make_unique<AstNode>(loc, AST_RANGE,
					AstNode::mkconst_int(loc, swapped ? lsb : msb, true), AstNode::mkconst_int(loc, swapped ? msb : lsb, true)));
		} else
			wire = std::make_unique<AstNode>(loc, AST_WIRE, std::make_unique<AstNode>(loc, AST_RANGE,
					AstNode::mkconst_int(loc, t.width - 1, true), AstNode::mkconst_int(loc, 0, true)));
		wire->str = t.name;
		wire->is_signed = t.is_signed;
		if (t.is_const) {
			log("Hierarchical reference %s.%s is the constant %s; rederiving the module.\n",
					log_id(name), log_id(t.name), log_signal(t.value));
			auto asgn = std::make_unique<AstNode>(loc, AST_ASSIGN, std::make_unique<AstNode>(loc, AST_IDENTIFIER),
					AstNode::mkconst_bits(loc, t.value.to_bits(), t.is_signed));
			asgn->children[0]->str = t.name;
			new_ast->children.push_back(std::move(wire));
			new_ast->children.push_back(std::move(asgn));
			continue;
		}
		if (!t.slice_of.empty()) {
			// fe192: a plain wire, the slice of the base reference
			auto sel = std::make_unique<AstNode>(loc, AST_IDENTIFIER, std::make_unique<AstNode>(loc, AST_RANGE,
					AstNode::mkconst_int(loc, t.slice_offset + t.width - 1, true), AstNode::mkconst_int(loc, t.slice_offset, true)));
			sel->str = t.slice_of;
			auto asgn = std::make_unique<AstNode>(loc, AST_ASSIGN, std::make_unique<AstNode>(loc, AST_IDENTIFIER), std::move(sel));
			asgn->children[0]->str = t.name;
			// (not a generate scope's wire: its head stays an upward name
			// for flatten and hierarchy)
			wire->set_attribute(ID(sv_hierref_slice), AstNode::mkconst_int(loc, 1, false));
			log("Hierarchical reference %s.%s is bits %d+:%d of the reference %s; rederiving the module.\n",
					log_id(name), log_id(t.name), t.slice_offset, t.width, log_id(t.slice_of));
			new_ast->children.push_back(std::move(wire));
			new_ast->children.push_back(std::move(asgn));
			continue;
		}
		if (t.up_rest.empty()) {
			wire->set_attribute(ID::hierconn, AstNode::mkconst_int(loc, 1, false));
			wire->set_attribute(ID(sv_hierref), AstNode::mkconst_int(loc, 1, false));
			log("Hierarchical reference %s.%s resolved to %d%s bits; rederiving the module.\n",
					log_id(name), log_id(t.name), t.width, t.is_signed ? " signed" : "");
		} else {
			wire->is_input = true;
			wire->port_id = ++max_port_id;
			// flatten connects it in each instantiating module
			wire->set_attribute(ID(sv_upward_ref), AstNode::mkconst_str(loc, t.up_rest));
			if (t.up_offset >= 0) {
				wire->set_attribute(ID(sv_upward_ref_offset), AstNode::mkconst_int(loc, t.up_offset, false));
				wire->set_attribute(ID(sv_upward_ref_width), AstNode::mkconst_int(loc, t.up_base_width, false));
			}
			log("Upward reference %s.%s resolved to %d%s bits in %d instantiating module(s); rederiving the module with an input port.\n",
					log_id(name), log_id(t.name), t.width, t.is_signed ? " signed" : "", GetSize(parents));
		}
		new_ast->children.push_back(std::move(wire));
	}
	bool intf_done = get_bool_attribute(ID::interfaces_replaced_in_module);
	auto intf_cells = interface_cells_of(this);
	RTLIL::Module *old_module = this;
	// fe200: a top's interface ports again (explode_top_interface_ports);
	// the AST kept for a later rederive stays without them
	std::unique_ptr<AstNode> kept_ast;
	if (has_top_interface_dummies(this)) {
		kept_ast = new_ast->clone();
		explode_top_interface_ports(design, new_ast.get());
	}
	RTLIL::Module *new_module = process_and_replace_module(design, this, new_ast.get(), std::move(kept_ast));
	redo_interface_ports(old_module, new_module, intf_cells);
	top_intf_driven_members_as_outputs(design, new_module);
	new_module->set_bool_attribute(ID(sv_hierrefs_resolved));
	// fe201: a reference declared now (a wire, an upward-reference input
	// port, a member's slice) is no longer implicitly declared.  The
	// read-time entry for it came over from the module before (carry_degraded
	// for a module with interface ports: a checker bound into
	// cv32e40x_controller_fsm, `.xif_commit_kill(core_i.xif_commit_if.commit.commit_kill)')
	// and, the reference being joined under its new name, flatten never
	// dropped it.  What still needs joining keeps its own reasons (below).
	{
		IdString attr = IdString("\\sv_degraded");
		if (new_module->has_attribute(attr)) {
			std::string cur = new_module->attributes.at(attr).decode_string(), kept;
			std::vector<std::string> drops;
			for (auto &t : targets)
				if (!t.is_mem && new_module->wire(RTLIL::escape_id(t.name)) != nullptr)
					drops.push_back(stringf("Identifier `%s' is implicitly declared. @", t.name.c_str()));
			size_t pos = 0;
			while (pos <= cur.size()) {
				size_t next = cur.find("; ", pos);
				std::string en = cur.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
				bool drop = false;
				for (auto &d : drops)
					if (en.rfind(d, 0) == 0)
						drop = true;
				if (!en.empty() && !drop)
					kept += (kept.empty() ? "" : "; ") + en;
				if (next == std::string::npos)
					break;
				pos = next + 2;
			}
			if (kept != cur) {
				if (kept.empty())
					new_module->attributes.erase(attr);
				else
					new_module->attributes[attr] = RTLIL::Const(kept);
			}
		}
	}
	if (any_member)
		mark_members(new_module);
	// fe190: a reference to an instance further up is joined only by
	// flatten (forwarded to the scope holding the head): until then it is
	// a free wire, so the module carries a reason flatten drops on joining
	// fe193: so is each element of a whole-array reference until flatten
	// joins it (by the element's name); without flatten it stays degraded
	for (auto &t : targets)
		if (t.is_mem) {
			IdString attr = IdString("\\sv_degraded");
			std::string cur = new_module->has_attribute(attr) ? new_module->attributes.at(attr).decode_string() : std::string();
			// fe195a: the reference is declared now; a read-time "implicitly
			// declared" entry for it can survive the rederivation (seen for
			// a module derived with parameters and an interface port) and,
			// the array being joined per element, flatten never dropped it:
			// the per-element entries below stand for it
			{
				std::string drop = stringf("Identifier `%s' is implicitly declared. @", t.name.c_str()), kept;
				size_t pos = 0;
				while (pos <= cur.size()) {
					size_t next = cur.find("; ", pos);
					std::string en = cur.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
					if (!en.empty() && en.rfind(drop, 0) != 0)
						kept += (kept.empty() ? "" : "; ") + en;
					if (next == std::string::npos)
						break;
					pos = next + 2;
				}
				cur = kept;
			}
			for (int k = std::min(t.mem_left, t.mem_right); k <= std::max(t.mem_left, t.mem_right); k++) {
				std::string reason = stringf("Hierarchical reference `%s[%d]' is not joined yet. @module %s", t.name.c_str(), k, log_id(new_module->name));
				if (cur.find(reason) == std::string::npos)
					cur += (cur.empty() ? "" : "; ") + reason;
			}
			new_module->attributes[attr] = RTLIL::Const(cur);
		}
	// fe194: so is a downward reference (a wire, a struct member, an
	// element): flatten joins it by name; without flatten it is a free wire
	for (auto &t : targets)
		if (t.pending_join || t.down_join) {
			IdString attr = IdString("\\sv_degraded");
			std::string cur = new_module->has_attribute(attr) ? new_module->attributes.at(attr).decode_string() : std::string();
			std::string reason = stringf("Hierarchical reference `%s' is not joined yet. @module %s", t.name.c_str(), log_id(new_module->name));
			if (cur.find(reason) == std::string::npos)
				new_module->attributes[attr] = RTLIL::Const(cur.empty() ? reason : cur + "; " + reason);
		}
	// an upward-reference port is connected by flatten only
	// (connect_upward_refs): until then it is a free input, so the module
	// carries a mark, which flatten does not pass on to the parent
	{
		IdString attr = IdString("\\sv_degraded");
		std::string cur = new_module->attributes.count(attr) ? new_module->attributes.at(attr).decode_string() : std::string();
		for (auto &t : targets)
			if (!t.up_rest.empty())
				cur += (cur.empty() ? "" : "; ") + stringf("Upward reference `%s' (`%s' in the instantiating module) is connected only by flatten.",
						t.name.c_str(), t.up_rest.c_str());
		if (!cur.empty())
			new_module->attributes[attr] = RTLIL::Const(cur);
	}
	if (intf_done)
		new_module->set_bool_attribute(ID::interfaces_replaced_in_module);
	return true;
}

// When an interface instance is found in a module, the whole RTLIL for the module will be rederived again
// from AST. The interface members are copied into the AST module with the prefix of the interface.
// A port connection selecting a modport of an interface (`.p(i.m)`, IEEE
// 1800-2017 25.5) connects the interface; the sub-module's port says which
// view it takes. Left alone it was an implicit wire, and the port stayed
// unconnected (CV32E40S cv32e40s_core).  fe146: cells inside generate blocks
// too, and in a module derived with interface ports, where hierarchy never
// runs expand_interfaces (caliptra el2_mem's `iccm` block:
// `.iccm_mem_export(mem_export_local.veer_iccm)`); there the interface is
// found from the instance in the AST.
static void rewrite_modport_connections(RTLIL::Design *design, AstNode *mod_ast,
		const dict<RTLIL::IdString, RTLIL::Module*> &local_interfaces)
{
	std::vector<AstNode*> cells_to_visit;
	std::function<void(AstNode*)> collect_cells = [&](AstNode *node) {
		for (auto &ch : node->children) {
			if (ch->type == AST_CELL)
				cells_to_visit.push_back(ch.get());
			else if (ch->type == AST_GENBLOCK || ch->type == AST_GENIF || ch->type == AST_GENCASE ||
					ch->type == AST_GENFOR || ch->type == AST_COND || ch->type == AST_BLOCK)
				collect_cells(ch.get());
		}
	};
	collect_cells(mod_ast);
	auto instance_interface = [&](const std::string &inst) -> RTLIL::Module* {
		for (auto &ch : mod_ast->children) {
			if (ch->type != AST_CELL || ch->str != inst || ch->children.empty() || ch->children[0]->type != AST_CELLTYPE)
				continue;
			const std::string &type = ch->children[0]->str;
			RTLIL::Module *m = design->module(type);
			if (m == nullptr)
				m = design->module("$abstract" + type);
			auto am = dynamic_cast<AstModule*>(m);
			if (am && am->ast && am->ast->type == AST_INTERFACE)
				return m;
		}
		return nullptr;
	};
	for (auto cell : cells_to_visit) {
		for (auto &arg : cell->children) {
			if (arg->type != AST_ARGUMENT || arg->children.size() != 1)
				continue;
			AstNode *id = arg->children[0].get();
			if (id->type != AST_IDENTIFIER || !id->children.empty())
				continue;
			size_t dot = id->str.rfind('.');
			if (dot == std::string::npos)
				continue;
			RTLIL::IdString base = id->str.substr(0, dot);
			RTLIL::Module *intf = nullptr;
			if (local_interfaces.count(base) > 0)
				intf = local_interfaces.at(base);
			else if (local_interfaces.count(base.str() + "_inst_from_top_dummy") > 0)
				intf = local_interfaces.at(base.str() + "_inst_from_top_dummy");
			else if ((intf = instance_interface(base.str() + "_inst_from_top_dummy")) == nullptr)
				intf = instance_interface(base.str());
			if (intf == nullptr || dynamic_cast<AstModule*>(intf) == nullptr)
				continue;
			if (find_modport(static_cast<AstModule*>(intf)->ast.get(), "\\" + id->str.substr(dot + 1)) != nullptr)
				id->str = base.str();
		}
	}
}

// A top module's interface ports (nothing instantiates the interface): a
// dummy instance `<port>_inst_from_top_dummy' per port, which hierarchy
// propagates down, and the port's members as wires.
// fe200: also applied when a top is rederived (resolve_hierrefs, a
// reprocess) from its kept AST, which is taken before this step: without it
// the rederived top had its interface ports with no dummy and no members,
// hierarchy no longer found the interface for the sub-module's port, and
// the sub-module stayed the variant without the interface (`.*' then named
// its exploded ports: cv32e40x_wrapper, core_i(.xif_result_if(..), .*))
static void explode_top_interface_ports(RTLIL::Design *design, AstNode *new_ast)
{
	auto loc = new_ast->location;
	for (size_t i =0; i<new_ast->children.size(); i++)
	{
		const auto& ch2 = new_ast->children[i];
		if (ch2->type == AST_INTERFACEPORT) { // Is an interface port
			std::string name_port = ch2->str; // Name of the interface port
			if (ch2->children.size() > 0) {
				for(size_t j=0; j<ch2->children.size();j++) {
					const auto& ch = ch2->children[j];
					if(ch->type == AST_INTERFACEPORTTYPE) { // Found the AST node containing the type of the interface
						std::pair<std::string,std::string> res = split_modport_from_type(ch->str);
						std::string interface_type = res.first;
						std::string interface_modport = res.second; // Is "", if no modport
						// fe173: read with -defer, the interface is still
						// `$abstract' here; a top module's interface port
						// gets the interface with its default parameters
						// (without it the members became 1-bit implicit nets)
						if (design->module(interface_type) == nullptr && design->module("$abstract" + interface_type) != nullptr)
							design->module("$abstract" + interface_type)->derive(design, {});
						if (design->module(interface_type) != nullptr) {
							// Add a cell to the module corresponding to the interface port such that
							// it can further propagated down if needed:
							auto celltype_for_intf = std::make_unique<AstNode>(loc, AST_CELLTYPE);
							celltype_for_intf->str = interface_type;
							auto cell_for_intf = std::make_unique<AstNode>(loc, AST_CELL, std::move(celltype_for_intf));
							cell_for_intf->str = name_port + "_inst_from_top_dummy";
							new_ast->children.push_back(std::move(cell_for_intf));

							// Get all members of this non-overridden dummy interface instance:
							RTLIL::Module *intfmodule = design->module(interface_type); // All interfaces should at this point in time (assuming
							                                                              // reprocess_module is called from the hierarchy pass) be
							                                                              // present in design->modules_
							AstModule *ast_module_of_interface = (AstModule*)intfmodule;
							std::string interface_modport_compare_str = "\\" + interface_modport;
							AstNode *modport = find_modport(ast_module_of_interface->ast.get(), interface_modport_compare_str); // modport == NULL if no modport
							// Iterate over all wires in the interface and add them to the module:
							explode_interface_port(new_ast, intfmodule, name_port, modport);
						}
						break;
					}
				}
			}
		}
	}
}

// whether a module was expanded as a top (has the dummy instances above)
static bool has_top_interface_dummies(RTLIL::Module *module)
{
	for (auto c : module->cells()) {
		const std::string &n = c->name.str();
		if (n.size() > 20 && n.compare(n.size() - 20, 20, "_inst_from_top_dummy") == 0)
			return true;
	}
	return false;
}

// fe207: a top's interface-port member without a modport is exploded as an
// inout.  What nothing in the module drives is a free input (the user's
// decision 2026-11-15), but a member the module itself drives (`assign
// c.w = ..', a process, a submodule's output) is an output: as an inout it
// was a free input and a driven net at once (ic3: "multiply-driven net ..
// not checked"; core-v-verif uvmt_cv32e40p_debug_assert's
// `cov_assert_if.is_wfi').  Only a member driven on every bit is changed;
// a partly driven one stays as it was.
static void top_intf_driven_members_as_outputs(RTLIL::Design *design, RTLIL::Module *module)
{
	if (!has_top_interface_dummies(module))
		return;
	std::vector<std::string> prefixes;
	for (auto c : module->cells()) {
		const std::string &n = c->name.str();
		if (n.size() > 20 && n.compare(n.size() - 20, 20, "_inst_from_top_dummy") == 0)
			prefixes.push_back(n.substr(0, n.size() - 20) + ".");
	}
	pool<RTLIL::SigBit> driven;
	auto mark = [&](const RTLIL::SigSpec &s) {
		for (auto b : s)
			if (b.wire)
				driven.insert(b);
	};
	for (auto &conn : module->connections())
		mark(conn.first);
	std::function<void(const RTLIL::CaseRule*)> walk = [&](const RTLIL::CaseRule *cs) {
		for (auto &a : cs->actions)
			mark(a.first);
		for (auto sw : cs->switches)
			for (auto c : sw->cases)
				walk(c);
	};
	for (auto &it : module->processes) {
		walk(&it.second->root_case);
		for (auto sy : it.second->syncs)
			for (auto &a : sy->actions)
				mark(a.first);
	}
	for (auto c : module->cells()) {
		if (c->type.begins_with("$")) {
			for (auto &p : c->connections())
				if (c->output(p.first))
					mark(p.second);
			continue;
		}
		RTLIL::Module *sub = design->module(c->type);
		if (sub == nullptr)
			continue;
		for (auto &p : c->connections()) {
			RTLIL::Wire *pw = sub->wire(p.first);
			if (pw && pw->port_output && !pw->port_input)
				mark(p.second);
		}
	}
	bool changed = false;
	for (auto w : module->wires()) {
		if (!w->port_input || !w->port_output)
			continue;
		const std::string &n = w->name.str();
		bool member = false;
		for (auto &pfx : prefixes)
			if (n.compare(0, pfx.size(), pfx) == 0)
				member = true;
		if (!member)
			continue;
		bool all = true;
		for (int i = 0; i < w->width && all; i++)
			if (!driven.count(RTLIL::SigBit(w, i)))
				all = false;
		if (!all)
			continue;
		w->port_input = false;
		changed = true;
		log("Interface port member %s of top module %s is driven by the module: an output port, not a free input.\n",
				log_id(w), log_id(module));
	}
	if (changed)
		module->fixup_ports();
}

void AstModule::expand_interfaces(RTLIL::Design *design, const dict<RTLIL::IdString, RTLIL::Module*> &local_interfaces)
{
	loadconfig();

	auto new_ast = ast->clone();
	auto loc = ast->location;
	for (auto &intf : local_interfaces) {
		std::string intfname = intf.first.str();
		RTLIL::Module *intfmodule = intf.second;
		pool<std::string> mems_done;
		for (auto w : intfmodule->wires()){
			if (is_intf_mem_element(w)) {
				std::string origname;
				if (auto mem = intf_member_memory(new_ast.get(), w, intfname, mems_done, origname))
					new_ast->children.push_back(std::move(mem));
				continue;
			}
			auto wire = intf_member_wire(new_ast.get(), intfmodule, w, intfname);
			std::string newname = w->name.unescape();
			newname = intfname + "." + newname;
			wire->str = newname;
			// fe174: driven by the instance's alias; the event is named
			// through the instance
			if (w->has_attribute(ID(sv_clockvar)))
				wire->set_attribute(ID(sv_clockvar), AstNode::mkconst_str(wire->location,
						clockvar_event_through(w->get_string_attribute(ID(sv_clockvar)), intfname)));
			new_ast->children.push_back(std::move(wire));
		}
	}

	auto ast_before_replacing_interface_ports = new_ast->clone();

	// Explode all interface ports. Note this will only have an effect on 'top
	// level' modules. Other sub-modules will have their interface ports
	// exploded via the derive(..) function
	explode_top_interface_ports(design, new_ast.get());

	rewrite_modport_connections(design, new_ast.get(), local_interfaces);
	// fe198: and in the AST kept for a later rederive (resolve_hierrefs, a
	// reprocess): taken before this rewrite, a rederive made `xif.cpu' an
	// implicit wire again (cv32e40s_core with core_sva bound into it from
	// cv32e40s_wrapper, its ports naming `core_i.cs_registers_i.mie_q')
	rewrite_modport_connections(design, ast_before_replacing_interface_ports.get(), local_interfaces);

	// Generate RTLIL from AST for the new module and add to the design,
	// renaming this module to move it out of the way.
	// fe151: the logic of an interface instance drives the members only
	// once flatten joins them (flatten_cell), so until then the module
	// carries a pending mark per such instance, which flatten drops.  The
	// interface of a top module's interface port is not instantiated
	// anywhere: its logic stays disconnected (h22 A7), a lasting mark.
	std::vector<std::string> intf_marks;
	for (auto &intf : local_interfaces)
		if (interface_has_logic(intf.second))
			intf_marks.push_back(stringf("Interface `%s' (%s) has logic that is connected only by flatten. @cell %s",
					intf.first.unescape(), intf.second->name.unescape(), intf.first.unescape()));
	for (auto &ch : new_ast->children)
		if (ch->type == AST_CELL && ch->str.size() > 20 && ch->str.compare(ch->str.size() - 20, 20, "_inst_from_top_dummy") == 0 &&
				!ch->children.empty() && ch->children[0]->type == AST_CELLTYPE &&
				interface_has_logic(design->module(ch->children[0]->str)))
			intf_marks.push_back(stringf("Interface port `%s' (%s) has logic, which is not connected to its members. @cell %s",
					RTLIL::unescape_id(ch->str.substr(0, ch->str.size() - 20)), RTLIL::unescape_id(ch->children[0]->str),
					RTLIL::unescape_id(ch->str)));
	RTLIL::Module* new_module =
		process_and_replace_module(design, this, new_ast.get(), std::move(ast_before_replacing_interface_ports));
	top_intf_driven_members_as_outputs(design, new_module);
	if (!intf_marks.empty()) {
		IdString attr = IdString("\\sv_degraded");
		std::string cur = new_module->attributes.count(attr) ? new_module->attributes.at(attr).decode_string() : std::string();
		for (auto &m : intf_marks)
			if (cur.find(m) == std::string::npos)
				cur += (cur.empty() ? "" : "; ") + m;
		new_module->attributes[attr] = RTLIL::Const(cur);
	}

	// Set the attribute "interfaces_replaced_in_module" so that it does not happen again.
	new_module->set_bool_attribute(ID::interfaces_replaced_in_module);
}

// create a new parametric module (when needed) and return the name of the generated module - WITH support for interfaces
// This method is used to explode the interface when the interface is a port of the module (not instantiated inside)
RTLIL::IdString AstModule::derive(RTLIL::Design *design, const dict<RTLIL::IdString, RTLIL::Const> &parameters, const dict<RTLIL::IdString, RTLIL::Module*> &interfaces, const dict<RTLIL::IdString, RTLIL::IdString> &modports, bool /*mayfail*/)
{
	std::unique_ptr<AstNode> new_ast = NULL;
	std::string modname = derive_common(design, parameters, &new_ast);

	// Since interfaces themselves may be instantiated with different parameters,
	// "modname" must also take those into account, so that unique modules
	// are derived for any variant of interface connections:
	std::string interf_info = "";

	bool has_interfaces = false;
	for(auto &intf : interfaces) {
		interf_info += intf.second->name.unescape();
		has_interfaces = true;
	}

	std::string new_modname = modname;
	if (has_interfaces)
		new_modname += "$interfaces$" + interf_info;


	if (!design->has(new_modname)) {
		if (!new_ast) {
			auto mod = dynamic_cast<AstModule*>(design->module(modname));
			new_ast = mod->ast->clone();
		}
		modname = new_modname;
		new_ast->str = modname;

		// Iterate over all interfaces which are ports in this module:
		for(auto &intf : interfaces) {
			RTLIL::Module * intfmodule = intf.second;
			std::string intfname = intf.first.str();
			// Check if a modport applies for the interface port:
			AstNode *modport = NULL;
			if (modports.count(intfname) > 0) {
				std::string interface_modport = modports.at(intfname).str();
				AstModule *ast_module_of_interface = (AstModule*)intfmodule;
				AstNode *ast_node_of_interface = ast_module_of_interface->ast.get();
				modport = find_modport(ast_node_of_interface, interface_modport);
			}
			// Iterate over all wires in the interface and add them to the module:
			explode_interface_port(new_ast.get(), intfmodule, intfname, modport);
		}
		rewrite_modport_connections(design, new_ast.get(), {});

		process_module(design, new_ast.get(), false);
		design->module(modname)->check();

		RTLIL::Module* mod = design->module(modname);

		// Now that the interfaces have been exploded, we can delete the dummy port related to every interface.
		for(auto &intf : interfaces) {
			if(mod->wire(intf.first) != nullptr) {
				// Normally, removing wires would be batched together as it's an
				//   expensive operation, however, in this case doing so would mean
				//   that a cell with the same name cannot be created (below)...
				// Since we won't expect many interfaces to exist in a module,
				//   we can let this slide...
				pool<RTLIL::Wire*> to_remove;
				to_remove.insert(mod->wire(intf.first));
				mod->remove(to_remove);
				mod->fixup_ports();
				// We copy the cell of the interface to the sub-module such that it
				//   can further be found if it is propagated down to sub-sub-modules etc.
				RTLIL::Cell *new_subcell = mod->addCell(intf.first, intf.second->name);
				new_subcell->set_bool_attribute(ID::is_interface);
				// fe151: flatten drops it (the interface is instantiated in a parent)
				new_subcell->set_bool_attribute(ID(sv_intf_port_copy));
			}
			else {
				log_error("No port with matching name found (%s) in %s. Stopping\n", intf.first, modname);
			}
		}

		// If any interfaces were replaced, set the attribute 'interfaces_replaced_in_module':
		if (interfaces.size() > 0) {
			mod->set_bool_attribute(ID::interfaces_replaced_in_module);
		}

		// fe151: the members are this module's ports, connected to the
		// instance whose parent carries the pending mark until flatten
		// joins the interface's logic (expand_interfaces)

	} else {
		modname = new_modname;
		log("Found cached RTLIL representation for module `%s'.\n", modname);
	}

	return modname;
}

// create a new parametric module (when needed) and return the name of the generated module - without support for interfaces
RTLIL::IdString AstModule::derive(RTLIL::Design *design, const dict<RTLIL::IdString, RTLIL::Const> &parameters, bool /*mayfail*/)
{
	bool quiet = lib || attributes.count(ID::blackbox) || attributes.count(ID::whitebox);

	std::unique_ptr<AstNode> new_ast = NULL;
	std::string modname = derive_common(design, parameters, &new_ast, quiet);

	if (!design->has(modname) && new_ast) {
		new_ast->str = modname;
		process_module(design, new_ast.get(), false, NULL, quiet);
		design->module(modname)->check();
	} else if (!quiet) {
		log("Found cached RTLIL representation for module `%s'.\n", modname);
	}

	return modname;
}

static std::string serialize_param_value(const RTLIL::Const &val) {
	std::string res;
	if (val.flags & RTLIL::ConstFlags::CONST_FLAG_STRING)
		res.push_back('t');
	if (val.flags & RTLIL::ConstFlags::CONST_FLAG_SIGNED)
		res.push_back('s');
	if (val.flags & RTLIL::ConstFlags::CONST_FLAG_REAL)
		res.push_back('r');
	if (val.flags & RTLIL::ConstFlags::CONST_FLAG_UNSIZED)
		res.push_back('u');
	else
		res += stringf("%d", GetSize(val));
	res.push_back('\'');
	res.append(val.as_string("?"));
	return res;
}

std::string AST::derived_module_name(std::string stripped_name, const std::vector<std::pair<RTLIL::IdString, RTLIL::Const>> &parameters) {
	std::string para_info;
	for (const auto &elem : parameters)
		para_info += stringf("%s=%s", elem.first, serialize_param_value(elem.second));

	if (para_info.size() > 60)
		return "$paramod$" + sha1(para_info) + stripped_name;
	else
		return "$paramod" + stripped_name + para_info;
}

// create a new parametric module (when needed) and return the name of the generated module
std::string AstModule::derive_common(RTLIL::Design *design, const dict<RTLIL::IdString, RTLIL::Const> &parameters, std::unique_ptr<AstNode>* new_ast_out, bool quiet)
{
	std::string stripped_name = name.str();
	(*new_ast_out) = nullptr;

	if (stripped_name.compare(0, 9, "$abstract") == 0)
		stripped_name = stripped_name.substr(9);

	int para_counter = 0;
	std::vector<std::pair<RTLIL::IdString, RTLIL::Const>> named_parameters;
	for (const auto& child : ast->children) {
		if (child->type == AST_TYPEDEF) {
			// type parameter: include string overrides in the derived name
			auto it = parameters.find(child->str);
			if (it != parameters.end() && (it->second.flags & RTLIL::CONST_FLAG_STRING) != 0) {
				named_parameters.emplace_back(child->str, it->second);
				continue;
			}
		}
		if (child->type != AST_PARAMETER)
			continue;
		para_counter++;
		auto it = parameters.find(child->str);
		if (it != parameters.end()) {
			if (!quiet)
				log("Parameter %s = %s\n", child->str, log_signal(it->second));
			named_parameters.emplace_back(child->str, it->second);
			continue;
		}
		it = parameters.find(stringf("$%d", para_counter));
		if (it != parameters.end()) {
			if (!quiet)
				log("Parameter %d (%s) = %s\n", para_counter, child->str, log_signal(it->second));
			named_parameters.emplace_back(child->str, it->second);
			continue;
		}
	}

	std::string modname = stripped_name;
	if (parameters.size()) // not named_parameters to cover hierarchical defparams
		modname = derived_module_name(stripped_name, named_parameters);

	if (design->has(modname))
		return modname;

	if (!quiet)
		log_header(design, "Executing AST frontend in derive mode using pre-parsed AST for module `%s'.\n", stripped_name);
	loadconfig();

	pool<IdString> rewritten;
	rewritten.reserve(GetSize(parameters));

	auto new_ast = ast->clone();
	auto loc = ast->location;
	if (!new_ast->attributes.count(ID::hdlname))
		new_ast->set_attribute(ID::hdlname, AstNode::mkconst_str(loc, stripped_name.substr(1)));

	// type parameters (declared as typedefs): splice in the override type
	std::vector<std::unique_ptr<AstNode>> enum_clones;
	for (auto& child : new_ast->children) {
		if (child->type != AST_TYPEDEF)
			continue;
		auto it = parameters.find(child->str);
		if (it == parameters.end() || (it->second.flags & RTLIL::CONST_FLAG_STRING) == 0)
			continue;
		std::string tname = it->second.decode_string();
		std::string tbase = tname.compare(0, 1, "\\") == 0 ? tname.substr(1) : tname;
		AstNode *resolved = nullptr;
		AstModule *scope_module = nullptr;   // the module the override's typedef came from, if any
		// `scope::name`: the instantiating module (its own typedef, qualified
		// by genrtlil so a module-local type reaches the child) or a package
		{
			size_t sep = tbase.rfind("::");
			if (sep != std::string::npos) {
				std::string scope = tbase.substr(0, sep), leaf = "\\" + tbase.substr(sep + 2);
				// a derived parent is already a `$paramod...` name; a parametric
				// one that is not yet derived is stored as `$abstract\name`.
				// Missing it here used to fall through to any package typedef
				// with the same leaf name (OpenTitan's many `state_e`).
				AstModule *am = nullptr;
				for (auto cand_scope : {scope[0] == '$' ? scope : "\\" + scope, "$abstract\\" + scope})
					if ((am = dynamic_cast<AstModule*>(design->module(RTLIL::IdString(cand_scope)))) != nullptr)
						break;
				if (am && am->ast)
					for (auto& cand : am->ast->children)
						if (cand->type == AST_TYPEDEF && cand->str == leaf) {
							resolved = cand.get();
							if (am->ast->type == AST_MODULE)
								scope_module = am;
							break;
						}
				tbase = tbase.substr(sep + 2);   // the bare name, for the fallbacks below
			}
		}
		// the override name comes from the instantiator's scope (often
		// unqualified via import); the parametric module sees the same
		// typedef package-qualified, so match a full name or a :: suffix
		auto matches = [&](const std::string &cname) {
			return cname == tname || cname == "\\" + tbase || (cname.size() > tbase.size() + 2 &&
					cname.compare(cname.size() - tbase.size(), tbase.size(), tbase) == 0 &&
					cname.compare(cname.size() - tbase.size() - 2, 2, "::") == 0);
		};
		// (only when the qualifier did not name it: the child also holds
		// package typedefs, and a `pkg::state_e` suffix match would replace
		// the parent's own `state_e`)
		if (!resolved)
			for (auto& cand : new_ast->children)
				if (cand->type == AST_TYPEDEF && matches(cand->str)) {
					resolved = cand.get();
					break;
				}
		// not the child's own typedef: a compilation-unit (file-scope)
		// typedef, or a package's (register v3 D0)
		if (!resolved)
			for (auto& g : design->verilog_globals)
				if (g && g->type == AST_TYPEDEF && matches(g->str)) {
					resolved = g.get();
					break;
				}
		if (!resolved)
			for (auto mod : design->modules()) {
				AstModule *am = dynamic_cast<AstModule*>(mod);
				if (!am || !am->ast || am->ast->type != AST_PACKAGE)
					continue;
				for (auto& cand : am->ast->children)
					if (cand->type == AST_TYPEDEF &&
							(matches(cand->str) || matches(am->ast->str + "::" + cand->str.substr(cand->str[0] == '\\' ? 1 : 0)))) {
						resolved = cand.get();
						break;
					}
				if (resolved)
					break;
			}
		if (resolved && !resolved->children.empty() && !child->children.empty()) {
			child->children[0] = resolved->children[0]->clone();
			// a struct/typedef override from the instantiating MODULE may
			// name other typedefs of that module (`addr_t addr;` inside
			// `ar_chan_t`, pulp axi): bring those along transitively, under
			// their own names, unless the child or the globals already have
			// them (register v3 D0 follow-up)
			if (scope_module) {
				// a name the parent sees only through a package import
				// (`module cva6 import ariane_pkg::*; #(localparam type
				// sbe_t = struct packed { cf_t cf; ... })`, fe98): name it
				// by its package, which resolves in any scope (IEEE 6.20.3:
				// the override type is the one the instantiating scope sees)
				auto qualify_import = [&](AstNode *c, const std::string &name, bool is_type) {
					for (auto &imp : scope_module->ast->children) {
						if (!imp || imp->type != AST_IMPORT)
							continue;
						bool listed = imp->children.empty();
						for (auto &it : imp->children)
							if (it && it->str == name)
								listed = true;
						if (!listed)
							continue;
						for (auto &pkg : design->verilog_packages) {
							if (!pkg || pkg->str != imp->str)
								continue;
							for (auto &o : pkg->children)
								if (o && o->str == name && (is_type ? o->type == AST_TYPEDEF :
										(o->type == AST_PARAMETER || o->type == AST_LOCALPARAM))) {
									if (!quiet)
										log("Type parameter %s: %s names %s through an import\n", child->str.c_str(), name.c_str(), pkg->str.c_str());
									c->str = pkg->str + "::" + c->str.substr(1);
									return true;
								}
						}
					}
					return false;
				};
				std::function<void(AstNode*)> bring = [&](AstNode *n) {
					for (auto &c : n->children) {
						if (!c)
							continue;
						if (c->type == AST_IDENTIFIER && !c->str.empty() && c->str.find("::") == std::string::npos) {
							// a range bound naming a parameter of the parent
							// (`logic [AddrWidth-1:0]`): bring it as a localparam
							// (the parent AST is the derived one, so overrides
							// are already substituted); a member of a struct
							// parameter (`logic [Cfg.u.w-1:0]`) brings `Cfg`
							std::string base = c->str.substr(0, c->str.find('.'));
							bool have = false;
							for (auto &k : new_ast->children)
								if ((k->type == AST_PARAMETER || k->type == AST_LOCALPARAM) && k->str == base)
									have = true;
							for (auto &k : enum_clones)
								if ((k->type == AST_PARAMETER || k->type == AST_LOCALPARAM) && k->str == base)
									have = true;
							bool found = have;
							if (!have)
								for (auto &k : scope_module->ast->children)
									if ((k->type == AST_PARAMETER || k->type == AST_LOCALPARAM) && k->str == base) {
										auto cl = k->clone();
										cl->type = AST_LOCALPARAM;
										// its folded value, when the parent has one
										auto fv = scope_module->folded_params.find(base);
										if (fv != scope_module->folded_params.end() && !cl->children.empty())
											cl->children[0] = fv->second->clone();
										if (!quiet)
											log("Type parameter %s: also brings parameter %s from %s\n", child->str.c_str(), base.c_str(), log_id(scope_module->name));
										// what it reads first (fe98: declaration order)
										bring(cl.get());
										enum_clones.push_back(std::move(cl));
										found = true;
										break;
									}
							if (!found)
								qualify_import(c.get(), base, false);
						}
						if (c->type == AST_WIRETYPE && !c->str.empty() && c->str.find("::") == std::string::npos) {
							bool have = false;
							for (auto &k : new_ast->children)
								if (k->type == AST_TYPEDEF && k->str == c->str)
									have = true;
							for (auto &k : enum_clones)
								if (k->type == AST_TYPEDEF && k->str == c->str)
									have = true;
							for (auto &g : design->verilog_globals)
								if (g && g->type == AST_TYPEDEF && g->str == c->str)
									have = true;
							bool found = have;
							if (!have)
								for (auto &k : scope_module->ast->children)
									if (k->type == AST_TYPEDEF && k->str == c->str) {
										auto cl = k->clone();
										if (!quiet)
											log("Type parameter %s: also brings %s from %s\n", child->str.c_str(), c->str.c_str(), log_id(scope_module->name));
										bring(cl.get());
										enum_clones.push_back(std::move(cl));
										found = true;
										break;
									}
							if (!found)
								qualify_import(c.get(), c->str, true);
						}
						bring(c.get());
					}
				};
				bring(child->children[0].get());
			}
			// an enum typedef refers to its AST_ENUM definition by name
			// (attribute enum_type); the child module needs that node too
			if (child->children[0]->attributes.count(ID::enum_type)) {
				std::string ename = child->children[0]->attributes.at(ID::enum_type)->str;
				bool have = false;
				for (auto& c : new_ast->children)
					if (c->type == AST_ENUM && c->str == ename)
						have = true;
				AstNode *enode = nullptr;
				if (!have) {
					for (auto& g : design->verilog_globals)
						if (g && g->type == AST_ENUM && g->str == ename)
							enode = g.get();
					if (!enode)
						for (auto mod : design->modules()) {
							AstModule *am = dynamic_cast<AstModule*>(mod);
							if (!am || !am->ast)
								continue;
							for (auto& c : am->ast->children)
								if (c->type == AST_ENUM && c->str == ename)
									enode = c.get();
						}
					if (enode)
						enum_clones.push_back(enode->clone());   // inserted after the loop (no mutation while iterating)
					else
						log_file_warning(child->location.to_loc(), "Type parameter override `%s` = `%s`: enum definition `%s` not found in any scope.\n",
								child->str.c_str(), tname.c_str(), ename.c_str());
				}
			}
			if (!quiet)
				log("Type parameter %s = %s\n", child->str.c_str(), tname.c_str());
		} else {
			log_file_warning(child->location.to_loc(), "Type parameter override `%s` = `%s` not resolved; keeping default.\n",
					child->str.c_str(), tname.c_str());
		}
		rewritten.insert(child->str);
	}
	// brought typedefs / parameters go just before the first rewritten type
	// parameter, so value parameters declared ahead of it (`Cfg` in
	// `#(Cfg, type w_t)`, whose members a brought `logic [Cfg.W-1:0]`
	// reads) stay declared first
	size_t at = 0;
	while (at < new_ast->children.size() && !(new_ast->children[at]->type == AST_TYPEDEF && rewritten.count(new_ast->children[at]->str)))
		at++;
	if (at == new_ast->children.size())
		at = 0;
	// in order, each after what it reads (fe98: inserting every one at
	// `at` reversed them, so a typedef brought after the parameter it
	// shared with an earlier one landed ahead of it: `C.u.w' unresolved);
	// enum definitions first, as before
	std::stable_partition(enum_clones.begin(), enum_clones.end(),
			[](const std::unique_ptr<AstNode> &e) { return e->type == AST_ENUM; });
	for (auto& e : enum_clones)
		new_ast->children.insert(new_ast->children.begin() + at++, std::move(e));

	para_counter = 0;
	for (auto& child : new_ast->children) {
		if (child->type != AST_PARAMETER)
			continue;
		para_counter++;
		auto it = parameters.find(child->str);
		if (it != parameters.end()) {
			if (!quiet)
				log("Parameter %s = %s\n", child->str, log_signal(it->second));
			goto rewrite_parameter;
		}
		it = parameters.find(stringf("$%d", para_counter));
		if (it != parameters.end()) {
			if (!quiet)
				log("Parameter %d (%s) = %s\n", para_counter, child->str, log_signal(it->second));
			goto rewrite_parameter;
		}
		continue;
	rewrite_parameter:
		// no value slot (a typed one keeps its placeholder slot)
		if (param_has_no_default(child.get()) &&
				!(!child->children.empty() && child->children[0]->attributes.count(ID(sv_no_default))))
			child->children.insert(child->children.begin(), nullptr);
		if ((it->second.flags & RTLIL::CONST_FLAG_REAL) != 0) {
			child->children[0] = std::make_unique<AstNode>(loc, AST_REALVALUE);
			child->children[0]->realvalue = std::stod(it->second.decode_string());
		} else if ((it->second.flags & RTLIL::CONST_FLAG_STRING) != 0)
			child->children[0] = AstNode::mkconst_str(loc, it->second.decode_string());
		else
			child->children[0] = AstNode::mkconst_bits(loc, it->second.to_bits(), (it->second.flags & RTLIL::CONST_FLAG_SIGNED) != 0, (it->second.flags & RTLIL::CONST_FLAG_UNSIZED) != 0);
		rewritten.insert(it->first);
	}

	if (GetSize(rewritten) < GetSize(parameters))
		for (const auto &param : parameters) {
			if (rewritten.count(param.first))
				continue;
			auto defparam = std::make_unique<AstNode>(loc, AST_DEFPARAM, std::make_unique<AstNode>(loc, AST_IDENTIFIER));
			defparam->children[0]->str = param.first.str();
			if ((param.second.flags & RTLIL::CONST_FLAG_STRING) != 0)
				defparam->children.push_back(AstNode::mkconst_str(loc, param.second.decode_string()));
			else
				defparam->children.push_back(AstNode::mkconst_bits(loc, param.second.to_bits(), (param.second.flags & RTLIL::CONST_FLAG_SIGNED) != 0));
			new_ast->children.push_back(std::move(defparam));
		}

	new_ast->fixup_hierarchy_flags(true);
	new_ast_out->reset(new_ast.release());
	return modname;
}

RTLIL::Module *AstModule::clone() const
{
	AstModule *new_mod = new AstModule;
	new_mod->name = name;
	cloneInto(new_mod);

	new_mod->ast = ast->clone();
	new_mod->nolatches = nolatches;
	new_mod->nomeminit = nomeminit;
	new_mod->nomem2reg = nomem2reg;
	new_mod->mem2reg = mem2reg;
	new_mod->noblackbox = noblackbox;
	new_mod->lib = lib;
	new_mod->nowb = nowb;
	new_mod->noopt = noopt;
	new_mod->icells = icells;
	new_mod->pwires = pwires;
	new_mod->autowire = autowire;
	new_mod->formal = formal;
	new_mod->svmode = svmode;
	for (auto &it : folded_params)
		new_mod->folded_params[it.first] = it.second->clone();
	new_mod->struct_members = struct_members;
	new_mod->struct_elem_members = struct_elem_members;
	new_mod->enum_items = enum_items;
	new_mod->packed_dims = packed_dims;
	new_mod->mem_shapes = mem_shapes;

	return new_mod;
}

void AstModule::loadconfig() const
{
	current_ast = NULL;
	flag_dump_ast1 = false;
	flag_dump_ast2 = false;
	flag_dump_vlog1 = false;
	flag_dump_vlog2 = false;
	flag_nolatches = nolatches;
	flag_nomeminit = nomeminit;
	flag_nomem2reg = nomem2reg;
	flag_mem2reg = mem2reg;
	flag_noblackbox = noblackbox;
	flag_lib = lib;
	flag_nowb = nowb;
	flag_noopt = noopt;
	flag_icells = icells;
	flag_pwires = pwires;
	flag_autowire = autowire;
	keep_sva_cells = formal;
	sv_mode_but_global_and_used_for_literally_one_condition = svmode;
}

void AstNode::formatted_input_error(std::string_view format, std::string str) const
{
	logger().formatted_error(location.to_loc(), "ERROR:", format, std::move(str));
}

YOSYS_NAMESPACE_END
