"""Placement model for the ReichArch desktop icon layer (stdlib only).

Icons live on a fixed grid. Positions are stored by entry name in
``~/.config/reichdesk/desktop-icons.json`` so a drag survives restarts, similar
to xfdesktop's per-screen icon file. The module contains no GTK code so the
grid/collision rules can be tested without a display.

Limitations: a single placement map is used for all outputs (multi-output is
not supported yet), and entries beyond the visible grid share the last free
cell rather than creating a scrollable desktop.
"""
import json
import os
import tempfile

CELL_W = 96
CELL_H = 92
MARGIN = 24
MAX_ENTRIES = 128


def validate_name(name):
    """Return an error message for an invalid icon name, else None."""
    name = (name or "").strip()
    if not name:
        return "Name cannot be empty"
    if name in (".", ".."):
        return "Invalid name"
    if "/" in name or "\0" in name:
        return "Name cannot contain '/'"
    if name.startswith("."):
        return "Hidden names are not shown on the desktop"
    if len(name.encode("utf-8", "surrogatepass")) > 255:
        return "Name is too long"
    return None


def rect_range(cells, anchor, focus):
    """Names whose cells fall inside the anchor..focus rectangle.

    ``cells`` maps name -> (col, row). Shift+arrow uses this to select the
    visible block between a fixed anchor and the moving focus; both endpoints
    are included and reversing the direction shrinks the block. Returns an
    empty set when either endpoint is missing.
    """
    if anchor not in cells or focus not in cells:
        return set()
    anchor_col, anchor_row = cells[anchor]
    focus_col, focus_row = cells[focus]
    col0, col1 = sorted((anchor_col, focus_col))
    row0, row1 = sorted((anchor_row, focus_row))
    return {name for name, (col, row) in cells.items()
            if col0 <= col <= col1 and row0 <= row <= row1}


class Placements:
    """Name -> grid cell mapping with deterministic free-cell assignment."""

    def __init__(self, path):
        self.path = path
        self.cells = {}
        self.used = {}

    # -- persistence -----------------------------------------------------

    def load(self):
        try:
            with open(self.path, encoding="utf-8") as handle:
                data = json.load(handle)
        except (OSError, ValueError):
            return
        icons = data.get("icons") if isinstance(data, dict) else None
        if not isinstance(icons, dict):
            return
        for name, cell in icons.items():
            if not isinstance(name, str):
                continue
            if not isinstance(cell, (list, tuple)) or len(cell) != 2:
                continue
            try:
                col, row = int(cell[0]), int(cell[1])
            except (TypeError, ValueError):
                continue
            if col < 0 or row < 0 or name in self.cells:
                continue
            if (col, row) in self.used:
                continue
            self.cells[name] = (col, row)
            self.used[(col, row)] = name

    def save(self):
        data = {
            "version": 1,
            "icons": {name: [col, row]
                      for name, (col, row) in sorted(self.cells.items())},
        }
        directory = os.path.dirname(self.path)
        temp = None
        try:
            os.makedirs(directory, exist_ok=True)
            fd, temp = tempfile.mkstemp(dir=directory, prefix=".icons-",
                                        text=True)
            with os.fdopen(fd, "w", encoding="utf-8") as handle:
                json.dump(data, handle, ensure_ascii=False, indent=1,
                          sort_keys=True)
                handle.write("\n")
                handle.flush()
                os.fsync(handle.fileno())
            os.replace(temp, self.path)
            return True
        except OSError:
            return False
        finally:
            if temp is not None:
                try:
                    os.unlink(temp)
                except OSError:
                    pass

    # -- queries ---------------------------------------------------------

    def cell_free(self, col, row, columns, rows):
        return (0 <= col < columns and 0 <= row < rows
                and (col, row) not in self.used)

    def first_free(self, columns, rows):
        for col in range(columns):
            for row in range(rows):
                if (col, row) not in self.used:
                    return col, row
        return (0, 0)

    def nearest_free(self, col, row, columns, rows):
        col = max(0, min(col, columns - 1))
        row = max(0, min(row, rows - 1))
        if self.cell_free(col, row, columns, rows):
            return col, row
        for radius in range(1, max(columns, rows) + 1):
            for dc in range(-radius, radius + 1):
                for dr in range(-radius, radius + 1):
                    if max(abs(dc), abs(dr)) != radius:
                        continue
                    cand = (col + dc, row + dr)
                    if self.cell_free(cand[0], cand[1], columns, rows):
                        return cand
        return self.first_free(columns, rows)

    # -- mutations -------------------------------------------------------

    def assign(self, names, columns, rows):
        """Reserve cells for ``names`` and return [(name, col, row)].

        Stored positions win when they are still in bounds and unoccupied;
        new entries fill column-major (top to bottom, then the next column),
        which matches the default XFCE icon flow.
        """
        self.used = {}
        kept = {}
        for name in names:
            cell = self.cells.get(name)
            if cell is None:
                continue
            col, row = cell
            if not (0 <= col < columns and 0 <= row < rows):
                continue
            if (col, row) in self.used:
                continue
            self.used[(col, row)] = name
            kept[name] = cell
        self.cells = kept
        result = []
        for name in names:
            cell = self.cells.get(name)
            if cell is None:
                cell = self.first_free(columns, rows)
                self.cells[name] = cell
                self.used[cell] = name
            result.append((name, cell[0], cell[1]))
        return result

    def move(self, name, col, row, columns, rows):
        """Move ``name`` to (col,row), swapping occupants like xfdesktop.

        Returns the cell finally used. Dropping onto another icon exchanges the
        two positions; a free target is used directly.
        """
        col = max(0, min(col, columns - 1))
        row = max(0, min(row, rows - 1))
        target = (col, row)
        current = self.cells.get(name)
        other = self.used.get(target)
        if other == name:
            return target
        if other is not None:
            if current is None:
                target = self.nearest_free(col, row, columns, rows)
                if target != (col, row):
                    other = self.used.get(target)
                else:
                    other = None
            if other is not None:
                # Swap: the occupant takes the dragged icon's old cell.
                self.cells[other] = current
                self.used[current] = other
        if current is not None and self.used.get(current) == name:
            del self.used[current]
        self.cells[name] = target
        self.used[target] = name
        return target

    def move_group(self, names, dcol, drow, columns, rows):
        """Shift a selection by a cell delta; False if it would displace others.

        Targets occupied by members of the selection are fine (they vacate);
        targets occupied by unselected icons abort the group move so the UI can
        fall back to moving just the dragged icon.
        """
        names = [name for name in names if name in self.cells]
        if not names:
            return False
        cells = {name: self.cells[name] for name in names}
        cols = [cell[0] for cell in cells.values()]
        line_rows = [cell[1] for cell in cells.values()]
        dcol = max(-min(cols), min(dcol, columns - 1 - max(cols)))
        drow = max(-min(line_rows), min(drow, rows - 1 - max(line_rows)))
        if dcol == 0 and drow == 0:
            return True
        selected = set(names)
        targets = {name: (cell[0] + dcol, cell[1] + drow)
                   for name, cell in cells.items()}
        for target in targets.values():
            occupant = self.used.get(target)
            if occupant is not None and occupant not in selected:
                return False
        for name in names:
            old = self.cells[name]
            if self.used.get(old) == name:
                del self.used[old]
        for name, target in targets.items():
            self.cells[name] = target
            self.used[target] = name
        return True

    def rename(self, old, new):
        cell = self.cells.pop(old, None)
        if cell is None:
            return
        if cell == self.cells.get(new):
            return
        self.used.pop(cell, None)
        self.cells[new] = cell
        self.used[cell] = new

    def forget(self, name):
        cell = self.cells.pop(name, None)
        if cell is not None and self.used.get(cell) == name:
            del self.used[cell]

    # -- pixels ----------------------------------------------------------

    @staticmethod
    def cell_at(x, y, origin_x, origin_y, columns, rows):
        col = int(round((x - origin_x) / float(CELL_W)))
        row = int(round((y - origin_y) / float(CELL_H)))
        return (max(0, min(col, columns - 1)),
                max(0, min(row, rows - 1)))

    @staticmethod
    def pixel(col, row, origin_x, origin_y):
        return (origin_x + col * CELL_W, origin_y + row * CELL_H)
