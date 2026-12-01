"""pyscript's language subset, which this code has to live inside.

pyscript does not import modules the way CPython does: it compiles their source
through its own AST evaluator, so `nibeopt_core.py` is executed by pyscript too,
not just by the app. Constructs missing from that evaluator fail at runtime on
the machine and nowhere else, so they are checked here. Each of these was a real
failure at load time, in this order:

1. a generator expression (`tuple(x for x in ...)`) -> NotImplementedError,
   "not implemented ast ast_generatorexp";
2. `task.executor(...)` with anything defined in the app, or any function
   imported from a module pyscript wrapped -> TypeError, "pyscript functions
   can't be called from task.executor";
3. f-strings with format specs, and `sorted(..., key=lambda ...)`, avoided as a
   precaution: they are not covered by the subset pyscript documents;
4. a `@property` on a module class: reading `actuator.min_step` handed back the
   getter object -> TypeError, "'EvalFunc' object is not callable";
5. a `@classmethod`: the same TypeError when called through the class;
6. `super().__init__(...)`: RuntimeError, "super(): __class__ cell not found";
7. `__post_init__` on a dataclass: silently never runs, the field keeps its
   default. This is the dangerous one, it fails with no error at all.

`@staticmethod`, list comprehensions with conditions, nested functions, and
calls from a method to a module-level function all work and are relied on.
"""

import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCES = ("nibeopt_core.py", "pyscript/nibeopt.py", "pyscript/vvm300-calibrate.py")

# Constructs the evaluator rejects or quietly ignores, with the symptom each one
# produced on the machine.
FORBIDDEN = (
    (r"^\s*@property\b", "@property: the attribute reads back as the getter object"),
    (r"^\s*@classmethod\b", "@classmethod: calling it raises 'EvalFunc' object is not callable"),
    (r"\bsuper\s*\(", "super(): RuntimeError, __class__ cell not found"),
    (r"\b__post_init__\b", "__post_init__: silently never runs"),
)


GENERATOR_EXPRESSION = re.compile(r"(sum|any|all|tuple|join|max|min|sorted)\([^)\[]*\bfor\b")


def lines_of(name):
    return enumerate((ROOT / name).read_text().splitlines(), 1)


def test_no_generator_expressions():
    offenders = [name + ":" + str(number) for name in SOURCES for number, line in lines_of(name)
                 if GENERATOR_EXPRESSION.search(line)]
    assert offenders == [], "generator expressions fail inside pyscript: " + str(offenders)


def test_no_key_lambdas():
    offenders = [name + ":" + str(number) for name in SOURCES for number, line in lines_of(name)
                 if "key=lambda" in line]
    assert offenders == [], "avoid key=lambda inside pyscript's evaluator: " + str(offenders)


def test_no_f_strings_in_the_interpreted_files():
    offenders = [name + ":" + str(number) for name in SOURCES for number, line in lines_of(name)
                 if re.search(r"\bf\"", line) or re.search(r"\bf'", line)]
    assert offenders == [], "f-strings are not in the subset pyscript documents: " + str(offenders)


def test_the_app_does_not_use_task_executor():
    app = (ROOT / "pyscript/nibeopt.py").read_text()
    calls = [number for number, line in enumerate(app.splitlines(), 1)
             if re.search(r"task\.executor\s*\(", line)]
    assert calls == [], (
        "task.executor rejects every function pyscript has wrapped, which is all of them: "
        + str(calls)
    )


def test_no_constructs_the_evaluator_mangles():
    offenders = []
    for name in SOURCES:
        for number, line in lines_of(name):
            for pattern, symptom in FORBIDDEN:
                if re.search(pattern, line):
                    offenders.append(name + ":" + str(number) + " " + symptom)
    assert offenders == [], "not in pyscript's subset: " + str(offenders)


def test_services_are_called_through_the_service_object():
    """`script.<name>(...)` in source is rewritten by pyscript at compile time, but
    `getattr(script, name)` resolves the bare name at runtime and raises
    "name 'script' is not defined" — which is how the first act write was lost."""
    offenders = []
    for name in SOURCES:
        for number, line in lines_of(name):
            if re.search(r"getattr\s*\(\s*(script|service|input_select|number|state)\b", line):
                offenders.append(name + ":" + str(number))
    assert offenders == [], "use service.call(domain, service, ...) instead: " + str(offenders)
