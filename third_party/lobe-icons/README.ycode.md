# lobe-icons in ycode

- Upstream: https://github.com/lobehub/lobe-icons (MIT, see `LICENSE`), the mono SVGs of `@lobehub/icons-static-svg` 1.106.0
  (https://unpkg.com/@lobehub/icons-static-svg@1.106.0/icons/<name>.svg), taken 2026-11-27.
- Only the marks ycode shows are here (`icons/`): the agents it drives and the model makers its menus name. They identify the
  agent the person installed; they are not ycode's own mark.
- `tools/gen-brand-icons.py` turns them into `src/ui/look/brandicons_table.c` (polygons, no SVG at run time); run it after
  adding or replacing one, `tests/run.sh` checks the table is current (`--check`).
- `antigravity.svg`: the same mono mark, from `@lobehub/icons-static-svg` 1.103.0, added 2026-11-29 for Antigravity (`agy`).
