---
name: nbinspect
description: Check local Jupyter notebooks without starting Python or opening a desktop window.
---

Use `nbinspect check --json PATH.ipynb` to check the notebook container and cell sources. The command exits 0 for an nbformat 4 notebook it can open and 1 for an invalid or unreadable file; errors also go to stderr. It does not import notebook code, fetch dependencies, or modify the file.

Use `nbinspect open PATH.ipynb` to open the desktop editor when a graphical session is available. The editor asks before running untrusted notebook code. Run All has the same local filesystem access as running Python in a terminal; do not approve notebook execution or environment changes on a user's behalf.
