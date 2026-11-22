import tree_sitter_c as tsc
from tree_sitter import Language, Parser

parser = Parser(Language(tsc.language()))
code = open("test.c", "rb").read()
tree = parser.parse(code)
print(tree.root_node)
