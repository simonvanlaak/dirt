"""Translate a closed subset of the installed Dirt predicates to QF_BV.
Reject unknown tokens, calls, operators or signatures. Ask Z3 for a counterexample
to each correspondence or invariant. No solver or Python dependency at runtime.
"""

import re
import subprocess

U = "(_ BitVec 64)"
TYPES = {"u64": U, "bool": "Bool"}
OPS = {
    "||": (1, "or"),
    "&&": (2, "and"),
    "==": (3, "="),
    "!=": (3, "distinct"),
    ">": (3, "bvugt"),
    "<": (3, "bvult"),
    "<=": (3, "bvule"),
    ">=": (3, "bvuge"),
    "-|": (4, "sat_sub"),
}
TOKEN = re.compile(r"[A-Za-z_]\w*(?:\.\w+)*|[0-9]+|==|!=|<=|>=|&&|\|\||-\||[(){}!,<>]")


def num(n):
    if not 0 <= int(n) < 2**64:
        raise ValueError(n)
    return f"(_ bv{int(n)} 64)"


class Predicate:
    def __init__(self, source):
        self.tokens = TOKEN.findall(source)
        if "".join(self.tokens) != re.sub(r"\s", "", source):
            raise ValueError(f"unsupported syntax {source}")
        self.tokens.reverse()

    def pop(self, expected=None):
        token = self.tokens.pop()
        if expected and token != expected:
            raise ValueError(f"expected {expected}, found {token}")
        return token

    def expr(self, minimum=0):
        t = self.pop()
        if t == "if":
            cond = self.expr()
            self.pop("{")
            yes = self.expr()
            self.pop("}")
            self.pop("else")
            if self.tokens[-1] == "if":
                no = self.expr()
            else:
                self.pop("{")
                no = self.expr()
                self.pop("}")
            left = f"(ite {cond} {yes} {no})"
        elif t == "(":
            left = self.expr()
            self.pop(")")
        elif t == "!":
            left = f"(not {self.expr(5)})"
        elif t.isdecimal():
            left = num(t)
        elif t.startswith("Yaml."):
            self.pop("(")
            args = [self.expr()]
            while self.tokens[-1] == ",":
                self.pop(",")
                args.append(self.expr())
            self.pop(")")
            left = f"({t} {' '.join(args)})"
        elif t.endswith((".wrap_rem", ".sat_sub")):
            var, method = t.split(".")
            self.pop("(")
            arg = self.expr()
            self.pop(")")
            op = "bvurem" if method == "wrap_rem" else "sat_sub"
            if op == "bvurem" and arg != num(2):
                raise ValueError("only remainder modulo two supported")
            left = f"({op} {var} {arg})"
        elif re.fullmatch(r"[a-z][a-z_]*", t):
            left = t
        else:
            raise ValueError(t)
        while self.tokens and self.tokens[-1] in OPS:
            prec, op = OPS[self.tokens[-1]]
            if prec < minimum:
                break
            self.pop()
            left = f"({op} {left} {self.expr(prec + 1)})"
        return left


def translate(name, source):
    match = re.fullmatch(
        r"fn (Yaml\.[\w.]+)\(([^()]*)\) -> (bool|u64) \{(.*)\}",
        source.strip(),
        re.DOTALL,
    )
    if not match or match[1] != name:
        raise ValueError(f"unexpected signature for {name}")
    args = [a.split(": ") for a in match[2].split(", ")]
    params = " ".join(f"({var} {TYPES[typ]})" for var, typ in args)
    body = Predicate(match[4])
    term = body.expr()
    if body.tokens:
        raise ValueError(body.tokens)
    return f"(define-fun {name} ({params}) {TYPES[match[3]]} {term})"


def one_of(c, values):
    return "(or " + " ".join(f"(= {c} {num(x)})" for x in values) + ")"


def between(lo, hi):
    return f"(and (bvule {num(lo)} x) (bvule x {num(hi)}))"


def prove(read):
    prelude = [
        "(set-logic QF_BV)",
        f"(define-fun sat_sub ((a {U}) (b {U})) {U} (ite (bvult a b) {num(0)} (bvsub a b)))",
    ]
    for fn in (
        "Token.is_blank",
        "Token.is_break",
        "Token.is_blankz",
        "Token.is_flow_ind",
        "Token.is_hex",
        "Token.hex_val",
        "Grammar.scalar",
        "Grammar.printable",
        "Grammar.plain_first",
        "Grammar.simple_key",
        "Grammar.node_arity",
        "Grammar.span",
        "Grammar.edge",
        "Directive.allowed",
        "Utf8.escape",
    ):
        name = "Yaml." + fn
        prelude.append(translate(name, read(name)))
    prelude += [f"(declare-const {v} {U})" for v in ("x", "y", "z", "i")]
    prelude += ["(declare-const flow Bool)"]
    printable = f"(or {one_of('x', [9, 10, 13, 133])} {between(32, 126)} {between(160, 55295)} {between(57344, 65533)} {between(65536, 1114111)})"
    flow_chars = list(map(ord, ",[]{}"))
    indicators = list(map(ord, "-?:,[]{}#&*!|>'\"%@`"))
    safe_next = f"(and (not {one_of('y', [0, 9, 10, 13, 32])}) (not (and flow {one_of('y', flow_chars)})))"
    checks = {
        "printable [1]": f"(= (Yaml.Grammar.printable x) {printable})",
        "Unicode scalar": f"(= (Yaml.Grammar.scalar x) (or {between(0, 55295)} {between(57344, 1114111)}))",
        "flow [23]": f"(= (Yaml.Token.is_flow_ind x) {one_of('x', flow_chars)})",
        "line break [26]": f"(= (Yaml.Token.is_break x) {one_of('x', [10, 13])})",
        "white [33]": f"(= (Yaml.Token.is_blank x) {one_of('x', [9, 32])})",
        "hex [36]": f"(= (Yaml.Token.is_hex x) (or {between(48, 57)} {between(65, 70)} {between(97, 102)}))",
        "hex digit value": f"(=> (Yaml.Token.is_hex x) (bvult (Yaml.Token.hex_val x) {num(16)}))",
        "plain first byte [126]": f"(= (Yaml.Grammar.plain_first x y flow) (ite {one_of('x', [45, 58, 63])} {safe_next} (and (bvugt x {num(32)}) (not {one_of('x', indicators)}))))",
        "directive run": f"(= (Yaml.Directive.allowed flow x) (or (not flow) {one_of('x', [2, 19])}))",
        "simple key": f"(= (Yaml.Grammar.simple_key x y z) (and (= x y) (bvult z {num(1025)})))",
        "node arity": f"(= (Yaml.Grammar.node_arity x y) (or (and (bvult x {num(5)}) (= y {num(0)})) (= x {num(5)}) (and (= x {num(6)}) (= ((_ extract 0 0) y) #b0)) (and (= x {num(7)}) (= y {num(1)}))))",
        "span bounds without overflow": "(= (Yaml.Grammar.span x y z) (bvule (bvadd ((_ zero_extend 1) x) ((_ zero_extend 1) y)) ((_ zero_extend 1) z)))",
        "safe child indexing": "(=> (and (Yaml.Grammar.span x y z) (bvult i y)) (and (bvuge (bvadd x i) x) (bvult (bvadd x i) z)))",
        "edge strict decrease": "(=> (Yaml.Grammar.edge x y) (bvult y x))",
        "edge induction step": "(=> (and (Yaml.Grammar.edge x y) (Yaml.Grammar.edge y z)) (Yaml.Grammar.edge x z))",
        "no self edge": "(not (Yaml.Grammar.edge x x))",
    }
    escapes = {
        97: 7,
        98: 8,
        118: 11,
        102: 12,
        101: 27,
        78: 133,
        95: 160,
        76: 8232,
        80: 8233,
    }
    checks["named escape values"] = (
        "(and "
        + " ".join(
            f"(=> (= x {num(k)}) (= (Yaml.Utf8.escape x) {num(v)}))"
            for k, v in escapes.items()
        )
        + f" (= (= (Yaml.Utf8.escape x) {num(0)}) (not {one_of('x', escapes)})))"
    )
    for goal in checks.values():
        prelude.extend(["(push)", f"(assert (not {goal}))", "(check-sat)", "(pop)"])
    answer = subprocess.run(
        ["z3", "-in"],
        input="\n".join(prelude),
        text=True,
        capture_output=True,
        timeout=60,
        check=False,
    )
    results = answer.stdout.splitlines()
    if answer.returncode or len(results) != len(checks):
        raise RuntimeError(answer.stderr + answer.stdout)
    for name, result in zip(checks, results):
        if result != "unsat":
            raise ValueError(f"{name} counterexample query returned {result}")
    print(f"{len(checks)} predicate and invariant checks proved by Z3")
