# Notebook Inspector

![Notebook Inspector with a sensor report](share/notebook-inspector.png)

A native, keyboard-driven `.ipynb` editor for Omarchy. Open and inspect notebooks without Python. Start a persistent local Python kernel only when you want to run code.

## Open and run

Open **Notebook Inspector** in the launcher, or run `nbinspect open report.ipynb`. Each window holds one notebook. Select a cell in the outline to jump to it; edit Python, Markdown, or raw cells in place. Text, tracebacks, static PNG/JPEG plots, and HTML tables render inline. Unsupported output formats (including interactive widgets) are preserved on save. Previews are bounded; the notebook retains the original output data.

Open **Environment → Prepare** on the first run. For an existing uv project, explicit environment actions use that project's manifest, lock, and environment. Otherwise the app keeps a lockable uv project in its own data directory, one per notebook folder. Add dependencies by package name, choose a Python version, or sync from the same panel. Stop the kernel before changing its environment. No dependencies are downloaded when opening a notebook. Cell execution has your normal user permissions, and relative paths are resolved from the notebook's directory.

| Shortcut | Action |
| --- | --- |
| Ctrl+N / Ctrl+O | New / open notebook |
| Ctrl+S / Ctrl+Shift+S | Save / Save As |
| Ctrl+E | Toggle the environment panel |
| Ctrl+Enter | Run the selected cell |
| Shift+Enter | Run and select the next cell |
| Ctrl+W / Ctrl+Q | Close notebook / quit |
| F1 / Ctrl+? | Keyboard help |

## Build and check

On Omarchy, use `bin/build`, then `cmake --install build --prefix ~/.local`. The app uses Qt 6 Quick and the desktop file chooser portal; execution also requires `uv` on `PATH`. `bin/test` runs the headless notebook and window tests. To include a real uv/Jupyter integration test, configure with `-DNBINSPECT_UV_TESTS=ON`; the test may resolve and download Python packages into a temporary project on the first run.

`nbinspect check --json report.ipynb` validates the notebook container and cell sources without opening a window. `nbinspect skill install` exposes that command to local agents.
