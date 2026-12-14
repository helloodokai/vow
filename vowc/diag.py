import json


class Diag:
    def __init__(self, severity, code, file, line, col, msg, fix=None):
        self.severity, self.code, self.file = severity, code, file
        self.line, self.col, self.msg, self.fix = line, col, msg, fix

    def to_json(self):
        d = {"severity": self.severity, "code": self.code, "file": self.file,
             "line": self.line, "col": self.col, "msg": self.msg}
        if self.fix:
            d["fix"] = self.fix
        return json.dumps(d)

    def pretty(self):
        s = f"{self.file}:{self.line}:{self.col}: {self.severity}[{self.code}]: {self.msg}"
        if self.fix:
            s += f"\n    fix: {json.dumps(self.fix)}"
        return s


class Diags:
    def __init__(self):
        self.items = []

    def err(self, code, where, msg, fix=None):
        file, line, col = _pos(where)
        self.items.append(Diag("error", code, file, line, col, msg, fix))

    def warn(self, code, where, msg, fix=None):
        file, line, col = _pos(where)
        self.items.append(Diag("warning", code, file, line, col, msg, fix))

    @property
    def has_errors(self):
        return any(d.severity == "error" for d in self.items)


def _pos(where):
    if isinstance(where, tuple):
        return where
    return (getattr(where, "file", "?"), getattr(where, "line", 0), getattr(where, "col", 0))
