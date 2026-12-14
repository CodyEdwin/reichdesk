#!/usr/bin/env python3
"""Unit checks for the desktop icon placement model (stdlib only)."""
import importlib.util
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PATH = os.path.join(HERE, "..", "lib", "reich_desktop_model.py")


def load():
    spec = importlib.util.spec_from_file_location("desktop_model", PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    model = load()

    # Column-major first-free assignment.
    with tempfile.TemporaryDirectory() as tmp:
        store = model.Placements(os.path.join(tmp, "icons.json"))
        placed = store.assign(["a", "b", "c"], 3, 2)
        assert placed == [("a", 0, 0), ("b", 0, 1), ("c", 1, 0)], placed
        assert store.save()
        assert store.cell_at(24 + 2 * model.CELL_W + 10,
                             38 + model.CELL_H + 10, 24, 38, 3, 2) == (2, 1)
        x, y = model.Placements.pixel(2, 1, 24, 38)
        assert (x, y) == (24 + 2 * model.CELL_W, 38 + model.CELL_H)

        # Reload keeps positions and fills new entries without collisions.
        again = model.Placements(os.path.join(tmp, "icons.json"))
        again.load()
        assert again.assign(["a", "b", "c", "d"], 3, 2) == [
            ("a", 0, 0), ("b", 0, 1), ("c", 1, 0), ("d", 1, 1)]

    # Dropping onto an occupant swaps the two positions.
        assert again.move("a", 1, 0, 3, 2) == (1, 0)
        assert again.cells["a"] == (1, 0)
        assert again.cells["c"] == (0, 0)
        assert again.used[(1, 0)] == "a"

        # Free cells are used directly; out-of-range targets are clamped.
        assert again.move("d", 2, 1, 3, 2) == (2, 1)
        assert again.move("d", 99, 99, 3, 2) == (2, 1)

        # Group moves shift a selection and refuse to displace outsiders.
        group = model.Placements(os.path.join(tmp, "group.json"))
        group.assign(["a", "b", "c"], 4, 3)
        assert group.move_group(["a", "b"], 1, 1, 4, 3)
        assert group.cells["a"] == (1, 1) and group.cells["b"] == (1, 2)
        assert group.cells["c"] == (0, 2)
        assert not group.move_group(["a", "b"], -1, 0, 4, 3)
        assert group.move_group(["a", "b"], -1, -1, 4, 3)
        assert group.cells["a"] == (0, 0) and group.cells["b"] == (0, 1)

        # Rename/forget keep the occupancy map consistent.
        again.rename("a", "z")
        assert again.used[(1, 0)] == "z"
        again.forget("z")
        assert (1, 0) not in again.used

        # Stale or colliding cells loaded from disk are dropped.
        with open(os.path.join(tmp, "icons.json"), "w", encoding="utf-8") as fh:
            fh.write('{"icons": {"x": [0,0], "y": [0,0], "bad": [-1,2]}}')
        loaded = model.Placements(os.path.join(tmp, "icons.json"))
        loaded.load()
        assert loaded.cells == {"x": (0, 0)}, loaded.cells

    # Shift+arrow range selection: rectangular, inclusive, order-independent.
    cells = {"a": (0, 0), "b": (2, 0), "c": (1, 1), "d": (0, 2)}
    assert model.rect_range(cells, "a", "b") == {"a", "b"}
    assert model.rect_range(cells, "b", "a") == {"a", "b"}
    assert model.rect_range(cells, "a", "d") == {"a", "d"}
    assert model.rect_range(cells, "a", "c") == {"a", "c"}
    assert model.rect_range(cells, "a", "a") == {"a"}
    assert model.rect_range(cells, "zz", "a") == set()

    assert model.validate_name("ok") is None
    assert model.validate_name("") is not None
    assert model.validate_name("a/b") is not None
    assert model.validate_name(".hidden") is not None
    assert model.validate_name("..") is not None
    assert model.validate_name("x" * 300) is not None
    print("desktop model tests: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
