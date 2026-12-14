"""Infer known dependencies from cell snapshots, without importing notebook modules."""

import ast
import io
import json
import sys
import textwrap
import tokenize
from importlib.machinery import PathFinder


# This is an allowlist, not a PyPI-name heuristic. Ambiguous imports (e.g.
# cv2 has several incompatible distributions) are intentionally left unresolved.
DISTRIBUTIONS = {name: name for name in (
    "altair", "bokeh", "catboost", "colorama", "cvxpy", "dask", "datasets",
    "duckdb", "fastai", "h5py", "jax", "keras", "lightgbm", "matplotlib",
    "numba", "numpy", "openpyxl", "optuna", "pandas", "patsy", "plotly",
    "polars", "pyarrow", "requests", "scipy", "seaborn", "shap", "statsmodels",
    "sympy", "tensorflow", "threadpoolctl", "torch", "torchaudio", "torchvision",
    "tqdm", "transformers", "xgboost",
)}
DISTRIBUTIONS.update({
    "IPython": "ipython",
    "PIL": "pillow",
    "bs4": "beautifulsoup4",
    "dateutil": "python-dateutil",
    "dotenv": "python-dotenv",
    "huggingface_hub": "huggingface-hub",
    "imblearn": "imbalanced-learn",
    "skimage": "scikit-image",
    "sklearn": "scikit-learn",
    "typing_extensions": "typing-extensions",
    "yaml": "pyyaml",
})

PYTHON_CELL_MAGICS = {"%%capture", "%%prun", "%%time", "%%timeit"}
GUARDS = tuple(getattr(ast, name) for name in (
    "If", "Try", "TryStar", "Match", "For", "AsyncFor", "While",
) if hasattr(ast, name))
STDLIB = getattr(sys, "stdlib_module_names", None)
DYNAMIC_CALLS = {"__import__", "import_module"}


def strip_escapes(source):
    """Replace IPython escape statements, not similar characters in Python strings."""
    lines = source.split("\n")
    first = previous = None
    escaped = changed = False
    try:
        for token in tokenize.generate_tokens(io.StringIO(source).readline):
            if token.type == tokenize.NEWLINE:
                if first is not None and (escaped or previous.string == "?"):
                    start = first.start[0] - 1
                    lines[start] = lines[start][:first.start[1]] + "pass"
                    for i in range(start + 1, token.start[0]):
                        lines[i] = ""
                    changed = True
                first = previous = None
                escaped = False
            elif token.type not in (tokenize.NL, tokenize.COMMENT, tokenize.INDENT,
                                    tokenize.DEDENT, tokenize.ENDMARKER) and token.string.strip():
                if token.string in ("%", "!", "?") and (previous is None or previous.string == "="):
                    escaped = True
                if first is None:
                    first = token
                previous = token
    except (tokenize.TokenError, SyntaxError):
        # If tokenization stops at unsupported input, the AST parse below still
        # has to accept the entire cell before any imports may be inferred.
        pass
    return "\n".join(lines) if changed else None


def parse_cell(source, report):
    source = textwrap.dedent(source.replace("\r\n", "\n").replace("\r", "\n"))
    head = source.lstrip()
    if head.startswith("%%"):
        # An arbitrary cell magic can give a foreign language to its whole body.
        # These few magics wrap Python, so strip the directive, not the body.
        if head.split(None, 1)[0] not in PYTHON_CELL_MAGICS:
            report("cell_magic")
            return None
        offset = len(source) - len(head)
        _, _, body = head.partition("\n")
        source = source[:offset] + "\n" + textwrap.dedent(body)
    try:
        return ast.parse(source)
    except (SyntaxError, ValueError, RecursionError) as error:
        stripped = strip_escapes(source)
        if stripped is not None:
            try:
                tree = ast.parse(stripped)
            except (SyntaxError, ValueError, RecursionError) as stripped_error:
                error = stripped_error
            else:
                report("line_magic")
                return tree
        report("syntax", line=getattr(error, "lineno", None) or 1)
        return None


def scan_cells(cells, notebook_directory):
    definite, guarded = {}, {}
    issues = []
    for cell in cells:
        index = cell["cell"]

        def report(kind, **fields):
            issues.append({"cell": index, "kind": kind, **fields})

        tree = parse_cell(cell["source"], report)
        if tree is None:
            continue
        dynamic = False
        pending = [(tree, False)]
        while pending:
            node, conditional = pending.pop()
            imports = guarded if conditional else definite
            if isinstance(node, ast.Import):
                for name in node.names:
                    imports.setdefault(name.name.partition(".")[0], index)
            elif isinstance(node, ast.ImportFrom):
                if node.level == 0:
                    imports.setdefault(node.module.partition(".")[0], index)
            elif isinstance(node, ast.Call):
                target = node.func
                dynamic |= ((isinstance(target, ast.Name) and target.id in DYNAMIC_CALLS)
                            or (isinstance(target, ast.Attribute) and target.attr in DYNAMIC_CALLS))
            conditional = conditional or isinstance(node, GUARDS)
            pending.extend((child, conditional) for child in ast.iter_child_nodes(node))
        if dynamic:
            report("dynamic")

    def stdlib_or_local(name):
        if name in sys.builtin_module_names:
            return True
        stdlib = name in STDLIB if STDLIB is not None else PathFinder.find_spec(name) is not None
        # Only check the root through the file finder; never import a local parent
        # to resolve a dotted name. This also covers namespace packages.
        return stdlib or PathFinder.find_spec(name, [notebook_directory]) is not None

    packages = set()
    for name, index in definite.items():
        if stdlib_or_local(name):
            continue
        if name in DISTRIBUTIONS:
            packages.add(DISTRIBUTIONS[name])
        else:
            issues.append({"cell": index, "kind": "unknown", "name": name})
    for name, index in guarded.items():
        if name not in definite and not stdlib_or_local(name):
            issues.append({"cell": index, "kind": "guarded", "name": name})
    issues.sort(key=lambda issue: (issue["cell"], issue["kind"], issue.get("name", "")))
    return {"packages": sorted(packages), "issues": issues}


if __name__ == "__main__":
    print(json.dumps(scan_cells(json.load(sys.stdin.buffer), sys.argv[1])))
