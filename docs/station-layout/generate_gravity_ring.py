"""Build Discovery One as a continuous vertical gallery with radial gravity."""

import math
from pathlib import Path

from station_blueprint import (
    CELLS_PER_M, LAMP, LAMP_CELLS, SLAB_CELLS, SPAWN_CELLS, SPAWN_POINT, block,
    grid_entry, mask_blocks, plan_axes, wall_segment, write_blueprint,
)

STATION = Path(__file__).resolve().parents[2] / "assets" / "station"
SCENE = "Discovery One"
ACCELERATION = 9.81
ROLL_DEGREES = 90.0
SIDES = 32
STEP = math.tau / SIDES
OUTER = 12 * CELLS_PER_M
INNER = 8 * CELLS_PER_M
THICKNESS = 2
CENTER = OUTER + THICKNESS
DEPTH = 4 * CELLS_PER_M
CLEAR = DEPTH - 2 * SLAB_CELLS
LAMP_COUNT = 12


def polar(radius, angle):
    return CENTER + radius * math.sin(angle), CENTER - radius * math.cos(angle)


def rim(radius, direction):
    # Offset half a side so the spawn stands on a horizontal panel.
    nodes = [tuple(map(round, polar(radius, (i + 0.5) * STEP))) for i in range(SIDES)]
    for a, b in zip(nodes, nodes[1:] + nodes[:1]):
        _, minor = plan_axes(2, (b[0] - a[0], b[1] - a[1]))
        outward = 1 if a[minor] > CENTER else -1
        yield wall_segment((*a, SLAB_CELLS), (*b, SLAB_CELLS), direction * outward * THICKNESS, CLEAR)


def side_plates():
    # Include cells touched by either rim, including the mitres.
    diameter = 2 * CENTER
    mask = [[INNER - THICKNESS - 1 <= math.hypot(x + 0.5 - CENTER, y + 0.5 - CENTER) <= CENTER + 1
             for x in range(diameter)] for y in range(diameter)]
    return mask_blocks(mask, 0) + mask_blocks(mask, DEPTH - SLAB_CELLS)


def gravity_zone(angle):
    # Each wedge reaches the centres of both neighbours. Their weights blend over one facet.
    corners = [(radius, angle + offset) for radius, offset in (
        (INNER - THICKNESS, -STEP), (CENTER, -STEP), (CENTER, STEP), (INNER - THICKNESS, STEP))]
    return {
        "footprint": [{"x": x / CELLS_PER_M, "y": y / CELLS_PER_M}
                      for x, y in (polar(r, a) for r, a in corners)],
        "roll_degrees": ROLL_DEGREES,
        "height": DEPTH / CELLS_PER_M,
        "transition_width": (OUTER + INNER) / (2 * CELLS_PER_M) * math.sin(STEP),
        "gravity": {"x": ACCELERATION * math.sin(angle), "y": 0, "z": -ACCELERATION * math.cos(angle)},
    }


def main():
    blocks = side_plates()
    for i in range(LAMP_COUNT):
        x, y = polar((OUTER + INNER) / 2, i * math.tau / LAMP_COUNT)
        cell = (round(x) - LAMP_CELLS // 2, round(y) - LAMP_CELLS // 2, CLEAR)
        blocks.append(block(LAMP, cell, (LAMP_CELLS, LAMP_CELLS, 1)))
    walls = [*rim(OUTER, 1), *rim(INNER, -1)]
    ring = grid_entry(1, blocks, walls, roll_degrees=ROLL_DEGREES)
    # Local Z runs along world -Y. Spawn markers use world axes.
    cell = (CENTER - SPAWN_CELLS // 2, -(DEPTH + SPAWN_CELLS) // 2, CENTER - OUTER)
    spawn = block(SPAWN_POINT, cell, (SPAWN_CELLS, SPAWN_CELLS, 1))
    zones = [gravity_zone(i * STEP) for i in range(SIDES)]
    write_blueprint(STATION / "blueprints" / f"{SCENE}.json", [spawn], grids=[ring], gravity_zones=zones)


if __name__ == "__main__":
    main()
