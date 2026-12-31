"""py check.py: every name that the bots' files use exists somewhere. A second here saves a journey that ends at a typing mistake."""
import builtins, dis, importlib, pathlib, sys, types


def missing(module):
    def walk(code):
        for i in dis.get_instructions(code):
            if i.opname in ("LOAD_GLOBAL", "LOAD_NAME") and not hasattr(module, i.argval) and not hasattr(builtins, i.argval):
                yield i.argval, code.co_name, i.positions.lineno if i.positions else code.co_firstlineno
        for c in code.co_consts:
            if isinstance(c, types.CodeType):
                yield from walk(c)
    source = pathlib.Path(module.__file__)
    for c in compile(source.read_text(encoding="utf-8"), str(source), "exec").co_consts:
        if isinstance(c, types.CodeType):
            yield from walk(c)


def main():
    bad = 0
    for f in sorted(pathlib.Path(__file__).parent.glob("*.py")):
        for name, where, line in sorted(set(missing(importlib.import_module(f.stem)))):
            if name.startswith("__") or name == where:
                continue
            bad += 1
            print("%s:%d %s: %s is not known" % (f.name, line, where, name))
    print("all names are known" if not bad else "%d unknown" % bad)
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
