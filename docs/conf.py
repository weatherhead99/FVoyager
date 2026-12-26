# Sphinx configuration for the FVoyager manual.
#
# Build:   pip install -r docs/requirements.txt   (and doxygen, for the C++ API)
#          sphinx-build -b html docs docs/_build/html
# or, from a CMake build configured with -DFV_BUILD_DOCS=ON:  cmake --build <dir> --target docs
#
# Pages are Markdown (MyST). The C++ API pages come from Doxygen's XML of the
# plugin SDK and fvcore headers (through Breathe); the Python API pages from
# the fvoyager package's docstrings (autodoc).

import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent

# The Python client is documented from its source tree, not an installed copy.
sys.path.insert(0, str(ROOT / "python" / "src"))

project = "FVoyager"
author = "the FVoyager authors"
copyright = "the FVoyager authors"
try:
    import fvoyager

    release = fvoyager.__version__
except Exception:  # its dependencies missing: the API pages will say so
    release = ""
version = release

extensions = [
    "myst_parser",
    "breathe",
    "sphinx.ext.autodoc",
    "sphinx.ext.napoleon",
    "sphinx.ext.intersphinx",
    "sphinx_copybutton",
]

source_suffix = {".md": "markdown", ".rst": "restructuredtext"}
root_doc = "index"
exclude_patterns = ["_build", "notes", "Thumbs.db", ".DS_Store"]

myst_enable_extensions = ["colon_fence", "deflist", "attrs_inline"]
myst_heading_anchors = 3

html_theme = "furo"
html_title = "FVoyager"
html_logo = str(ROOT / "data" / "icons" / "fvoyager-small.svg")
html_favicon = str(ROOT / "data" / "icons" / "fvoyager-32.png")

autodoc_member_order = "bysource"
autodoc_typehints = "description"
autodoc_default_options = {"members": True, "undoc-members": True}

# The Python client's docstrings list settings as aligned "name  meaning"
# tables. Shown as written (a literal block) rather than read as reST.
_TABLE_ROW = re.compile(r"^(\S+(, \S+)?)(\s{2,}\S|$)")


def _tables_as_literal(app, what, name, obj, options, lines):
    out, i = [], 0
    while i < len(lines):
        start = i
        while i < len(lines) and lines[i].strip():
            i += 1
        block = lines[start:i]
        table = (len(block) > 1 and _TABLE_ROW.match(block[0]) and not block[0].endswith((".", ":"))
                 and any(l.startswith(" ") for l in block[1:]))
        if table:
            out += ["::", ""] + ["    " + l for l in block]
        else:
            out += block
        while i < len(lines) and not lines[i].strip():
            out.append(lines[i])
            i += 1
    lines[:] = out


def setup(app):
    app.connect("autodoc-process-docstring", _tables_as_literal)


# Breathe declares a file's namespace (fv) once per header shown.
suppress_warnings = ["duplicate_declaration.cpp"]

intersphinx_mapping = {
    "python": ("https://docs.python.org/3", None),
    "numpy": ("https://numpy.org/doc/stable", None),
}

# --- C++ API: Doxygen XML for Breathe -------------------------------------
DOXYGEN_XML = HERE / "_build" / "doxygen" / "xml"
breathe_projects = {"fvoyager": str(DOXYGEN_XML)}
breathe_default_project = "fvoyager"
breathe_default_members = ("members",)


def _run_doxygen() -> None:
    doxygen = shutil.which("doxygen")
    if not doxygen:
        print("warning: doxygen not found; the C++ API pages will be empty", file=sys.stderr)
        return
    (HERE / "_build" / "doxygen").mkdir(parents=True, exist_ok=True)
    subprocess.run([doxygen, "Doxyfile"], cwd=HERE, check=True)


_run_doxygen()
