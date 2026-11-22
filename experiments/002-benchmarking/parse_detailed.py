import tree_sitter_c as tsc
from tree_sitter import Language, Parser

parser = Parser(Language(tsc.language()))
code = open("test0.c", "rb").read()
tree = parser.parse(code)

def dump_cst(node, indent=0):
    text = code[node.start_byte:node.end_byte].decode("utf8")
    # Only print leaf text so it stays readable
    leaf_preview = f" -> {repr(text)}" if node.child_count == 0 else ""
    print(f"{'  ' * indent}{node.type} [{node.start_byte}:{node.end_byte}]{leaf_preview}")
    for child in node.children:
        dump_cst(child, indent + 1)

dump_cst(tree.root_node)
