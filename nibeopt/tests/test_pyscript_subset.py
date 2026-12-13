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

import builtins
import pathlib
import re
import symtable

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


def test_the_owners_controls_are_wired_to_a_tick():
    """A helper nothing listens to is a control that only works every quarter hour.

    The mode dropdown and the three temperatures each carry a state trigger, so a
    flipped switch or a moved slider replans on its own instead of waiting for the
    cron. This is a text check because the app is never executed by the tests; what
    it protects is the wiring, which is the part that silently goes missing when a
    CONFIG key is renamed.
    """
    source = (ROOT / "pyscript" / "nibeopt.py").read_text(encoding="utf-8")
    triggers = " ".join(re.findall(r"@state_trigger\(\s*(.*?)\)\s*\ndef ", source, re.S))
    for key in ("mode_entity", "target_entity", "temp_min_entity", "temp_max_entity"):
        name = 'CONFIG["' + key + '"]'
        assert name in source, "the app no longer reads " + name
        assert name in triggers, "nothing triggers a tick on " + name


# Names pyscript injects into the module scope of an app. The app is compiled by
# pyscript's own evaluator, so these never appear in the source; listing them here is
# what lets the check below tell a typo from the framework.
PYSCRIPT_GLOBALS = frozenset((
    "log", "state", "service", "task", "pyscript", "hass", "event", "sun",
    "state_trigger", "time_trigger", "event_trigger", "time_active", "state_active",
    "pyscript_compile", "pyscript_executor", "input_select", "input_number",
    "input_boolean", "input_text", "input_datetime", "number", "select", "switch",
    "notify", "mqtt", "ping", "shell", "handler", "async_trigger",
    "persistent_notification", "button",
))


def undefined_globals(name):
    """Names the file reads but nothing in it ever binds.

    pyscript resolves a bare name at call time, so a name that is never assigned and
    never imported fails only on the machine, only on the tick that reaches it -- a
    live `hold_bias_steps=bias` with no `bias` in scope raised NameError inside the
    quarter-hour tick and published nothing. `symtable` sees exactly what the compiler
    sees, so the whole class of typo is caught here instead.
    """
    path = ROOT / name
    source = path.read_text(encoding="utf-8")
    table = symtable.symtable(source, str(path), "exec")
    bound = set(table.get_identifiers()) | set(dir(builtins)) | PYSCRIPT_GLOBALS
    offenders = []

    def walk(tbl, trail):
        for symbol in tbl.get_symbols():
            if not symbol.is_global():
                continue
            if symbol.is_assigned() or symbol.is_imported() or symbol.is_parameter():
                continue
            if symbol.get_name() in bound:
                continue
            offenders.append(name + ":" + trail + tbl.get_name() + "/" + symbol.get_name())
        for child in tbl.get_children():
            walk(child, trail)

    walk(table, "")
    return offenders


def test_nothing_reads_a_name_the_file_never_binds():
    offenders = [problem for name in SOURCES for problem in undefined_globals(name)]
    assert offenders == [], "undefined names would fail at runtime: " + str(offenders)


def test_a_finished_stretch_is_published_before_the_next_one_starts():
    """The measurement lives at the *end* of a held offset, so it has to be kept.

    `_stretch_update` reset its window in place, which threw the finished number away:
    the probe that held -7 for three hours lost its drop the moment the plan wrote the
    next offset. Text-level, like the trigger check above, because the app is never
    executed by the tests -- what it protects is the ordering that makes the record
    survive, which is one line and easy to lose in a refactor.
    """
    source = (ROOT / "pyscript" / "nibeopt.py").read_text(encoding="utf-8")
    body = source.split("def _stretch_update", 1)[1].split("def _finish_stretch", 1)[0]
    finished = body.find("_finish_stretch(now")
    reset = body.find('_stretch["offset"] = offset')
    assert finished != -1, "the stretch recorder never publishes what it measured"
    assert finished < reset, "the finished stretch has to be published before the reset"
    assert 'state.set(\n        "pyscript.nibeopt_stretch_last"' in source
