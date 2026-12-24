"""AST node classes. Every node has file/line/col. Expressions get .ty from the checker."""


class Node:
    _fields = ()

    def __init__(self, *args, at=None, **kw):
        for f, a in zip(self._fields, args):
            setattr(self, f, a)
        for f in self._fields[len(args):]:
            setattr(self, f, kw.pop(f, None))
        for k, v in kw.items():
            setattr(self, k, v)
        if at is not None:
            self.file, self.line, self.col = at.file, at.line, at.col
        self.ty = getattr(self, "ty", None)

    def __repr__(self):
        return f"{type(self).__name__}({', '.join(repr(getattr(self, f)) for f in self._fields)})"


def node(name, fields):
    return type(name, (Node,), {"_fields": tuple(fields.split())})


# syntactic types
TName = node("TName", "name")
TSlice = node("TSlice", "elem")
TArray = node("TArray", "n elem")
TGeneric = node("TGeneric", "name args")
TFn = node("TFn", "params ret uses")            # fn(i64) -> str uses Db

# expressions
Int = node("Int", "val suffix")
Float = node("Float", "val suffix")
Str = node("Str", "val")
Bool = node("Bool", "val")
Name = node("Name", "id")
Unary = node("Unary", "op e")
Binary = node("Binary", "op l r")
Cast = node("Cast", "e tyx")
IfE = node("IfE", "cond a b")                     # if c { a } else { b } as a value
Call = node("Call", "fn args type_arg")          # type_arg: list of type args or None
FString = node("FString", "parts")                # parts: bytes | (expr, digits)
Index = node("Index", "base idx")
SliceE = node("SliceE", "base lo hi")
Field = node("Field", "base name")
StructLit = node("StructLit", "name fields")      # fields: [(name, expr)]
ArrayLit = node("ArrayLit", "elems")
ArrayRep = node("ArrayRep", "elem count")

# statements
Let = node("Let", "is_var name tyx init")
Assign = node("Assign", "target op value")
If = node("If", "cond then els")
While = node("While", "cond body")
For = node("For", "var lo hi iter body")
ParFor = node("ParFor", "var lo hi body")
ArenaB = node("ArenaB", "body")
Match = node("Match", "subject arms")              # arms: [Arm]
Arm = node("Arm", "variant binds body")            # variant None means "_"
Return = node("Return", "e")
Break = node("Break", "")
Continue = node("Continue", "")
Check = node("Check", "e text")          # `check e;` inside a scenario
ExprStmt = node("ExprStmt", "e")
Block = node("Block", "stmts")

# declarations
Param = node("Param", "mut name tyx")
Clause = node("Clause", "kind e text")
Fn = node("Fn", "name params ret uses requires ensures examples body extern")  # extern: None|'c'|'rt'
Import = node("Import", "path")
Link = node("Link", "kind lib")                  # kind: 'link' | 'framework'
Page = node("Page", "uses name calls")           # page uses Net("host"), Microphone;  what an app's page may reach; page "call.html" uses WebRTC calls f;
Struct = node("Struct", "name fields")             # fields: [(name, tyx)]
Union = node("Union", "name variants")             # variants: [(name, [tyx])]
Const = node("Const", "name tyx value")
TypeDecl = node("TypeDecl", "name tyx")       # type UserId = i64;
