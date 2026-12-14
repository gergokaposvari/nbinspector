# Notebook Inspector

![Notebook Inspector with a sensor report](share/notebook-inspector.png)

A native, keyboard-driven `.ipynb` editor for Omarchy. Open and inspect notebooks without Python. Start a persistent local Python kernel only when you want to run code.

## Open and run

Open **Notebook Inspector** in the launcher, or run `nbinspect open report.ipynb`. Each window holds one notebook. Click a cell to select it, or press **F2** to edit the selected cell. Python is highlighted in previews and while editing. Text, tracebacks, static PNG/JPEG plots, and HTML tables render inline. Unsupported output formats (including interactive widgets) are preserved on save. Previews are bounded; the notebook retains the original output data.

Open **Environment → Prepare** before the first run. For a notebook-managed environment, Prepare scans the Python cells for static imports and adds recognized packages with `uv add` (for example, `sklearn` → `scikit-learn`). It skips standard-library and local modules, reports unfamiliar imports in the activity log, and never executes the scanned cells. Add unfamiliar or dynamic dependencies by distribution name in the environment panel. For an existing uv project, Prepare installs only the kernel support packages; inferred dependencies are never added to it. Opening a notebook does not download anything. Cell execution has your normal user permissions and uses the notebook's directory as its working directory.

| Shortcut | Action |
| --- | --- |
| Ctrl+N / Ctrl+O | New / open notebook |
| Ctrl+S / Ctrl+Shift+S | Save / Save As |
| Ctrl+E | Toggle the environment panel |
| F2 | Edit the selected cell |
| Ctrl+Enter | Run the selected cell |
| Shift+Enter | Run and select the next cell |
| Ctrl+W / Ctrl+Q | Close notebook / quit |
| F1 / Ctrl+? | Keyboard help |

## Appearance

**Midnight Iris** is the default and does not follow the desktop theme. Import a JSON palette using **Import Theme…** in the notebook menu, or preview it for one launch with `nbinspect open --theme palette.json report.ipynb`. **Use Default Theme** clears a saved override. A partial palette inherits the app's dark or light colors based on its background.

```json
{
  "name": "Warm Paper",
  "colors": {
    "background": "#faf7f0",
    "accent": "#285045",
    "syntaxKeyword": "#5a315f",
    "syntaxString": "#297154"
  }
}
```

Optional colors include `surface`, `toolbar`, `editor`, `output`, `foreground`, `muted`, `border`, `accentSoft`, `selection`, `red`, `green`, `cyan`, `amber`, `syntaxDefinition`, `syntaxDecorator`, `syntaxBuiltin`, `syntaxNumber`, `syntaxComment`, and `syntaxOperator`. Use `#RRGGBB` values.

## Build and check

On Omarchy, use `bin/build`, then `cmake --install build --prefix ~/.local`. The app uses Qt 6 Quick and the desktop file chooser portal; execution also requires `uv` on `PATH`. `bin/test` runs the headless notebook and window tests. To include a real uv/Jupyter integration test, configure with `-DNBINSPECT_UV_TESTS=ON`; the test may resolve and download Python packages into a temporary project on the first run.

`nbinspect check --json report.ipynb` validates the notebook container and cell sources without opening a window. `nbinspect skill install` exposes that command to local agents.
