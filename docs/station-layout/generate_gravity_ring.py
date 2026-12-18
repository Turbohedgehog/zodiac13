"""Build Discovery One as a continuous vertical gallery with radial gravity."""

import math
from pathlib import Path

from station_blueprint import (
    CELLS_PER_M, LAMP, LAMP_CELLS, SLAB_CELLS, block, plan_axes, wall_segment,
)

STATION = Path(__file__).resolve().parents[2] / "assets" / "station"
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


def rim_nodes(radius):
    # Offset half a side to put a flat panel at each cardinal direction.
    return [tuple(map(round, polar(radius, (i + 0.5) * STEP))) for i in range(SIDES)]


def rim(nodes, direction):
    for a, b in zip(nodes, nodes[1:] + nodes[:1]):
        _, minor = plan_axes(2, (b[0] - a[0], b[1] - a[1]))
        outward = 1 if a[minor] > CENTER else -1
        yield wall_segment((*a, SLAB_CELLS), (*b, SLAB_CELLS), direction * outward * THICKNESS, CLEAR)


def clip_outline(outline, axis, line, sign):
    """Keep the part on one side of an axis-aligned line, snapping shared cuts to the same grid corners."""
    result = []
    for a, b in zip(outline, outline[1:] + outline[:1]):
        distance_a, distance_b = sign * (a[axis] - line), sign * (b[axis] - line)
        if distance_a >= 0:
            result.append(a)
        if distance_a * distance_b < 0:
            across = 1 - axis
            intersection = list(a)
            intersection[axis] = line
            intersection[across] = round(a[across] + (b[across] - a[across]) * distance_a / (distance_a - distance_b))
            result.append(tuple(intersection))
    return result


def around_hatch(outline, hatch):
    x, y, width, height = hatch
    if (max(p[0] for p in outline) <= x or min(p[0] for p in outline) >= x + width
            or max(p[1] for p in outline) <= y or min(p[1] for p in outline) >= y + height):
        yield outline
        return
    for axis, line, sign in ((0, x, -1), (0, x + width, 1), (1, y, -1), (1, y + height, 1)):
        yield clip_outline(outline, axis, line, sign)
        outline = clip_outline(outline, axis, line, -sign)


def side_plates(hatches):
    inner, outer = rim_nodes(INNER - THICKNESS), rim_nodes(OUTER + THICKNESS)
    for i in range(SIDES):
        next_i = (i + 1) % SIDES
        outline = [inner[i], outer[i], outer[next_i], inner[next_i]]
        near = [outline]
        for hatch in hatches:
            near = [piece for polygon in near for piece in around_hatch(polygon, hatch) if piece]
        for z, pieces in ((0, near), (DEPTH - SLAB_CELLS, [outline])):
            for piece in pieces:
                corners = []
                for a, b, c in zip(piece[-1:] + piece[:-1], piece, piece[1:] + piece[:1]):
                    if (b[0] - a[0]) * (c[1] - b[1]) != (b[1] - a[1]) * (c[0] - b[0]):
                        corners.append(b)
                polygons = ([corners] if 3 <= len(corners) <= 4 else
                            [[corners[0], corners[j], corners[j + 1]] for j in range(1, len(corners) - 1)])
                for polygon in polygons:
                    yield {"panel_outline": [{"x": x, "y": y, "z": z} for x, y in polygon]}


def gravity_zone(angle, origin=(0, 0, 0), yaw_degrees=0.0):
    # Each wedge reaches the centres of both neighbours. Their weights blend over one facet.
    corners = [(radius, angle + offset) for radius, offset in (
        (INNER - THICKNESS, -STEP), (CENTER, -STEP), (CENTER, STEP), (INNER - THICKNESS, STEP))]
    yaw = math.radians(yaw_degrees)
    horizontal = ACCELERATION * math.sin(angle)
    return {
        **({"origin": dict(zip("xyz", (cell / CELLS_PER_M for cell in origin)))} if any(origin) else {}),
        "footprint": [{"x": x / CELLS_PER_M, "y": y / CELLS_PER_M}
                      for x, y in (polar(r, a) for r, a in corners)],
        "roll_degrees": ROLL_DEGREES,
        **({"yaw_degrees": yaw_degrees} if yaw_degrees else {}),
        "height": DEPTH / CELLS_PER_M,
        "transition_width": (OUTER + INNER) / (2 * CELLS_PER_M) * math.sin(STEP),
        "gravity": {"x": horizontal * math.cos(yaw), "y": horizontal * math.sin(yaw) if yaw_degrees else 0,
                    "z": -ACCELERATION * math.cos(angle)},
    }


def ring_geometry(hatches):
    blocks = list(side_plates(hatches))
    for i in range(LAMP_COUNT):
        x, y = polar((OUTER + INNER) / 2, i * math.tau / LAMP_COUNT)
        cell = (round(x) - LAMP_CELLS // 2, round(y) - LAMP_CELLS // 2, CLEAR)
        blocks.append(block(LAMP, cell, (LAMP_CELLS, LAMP_CELLS, 1)))
    walls = [*rim(rim_nodes(OUTER), 1), *rim(rim_nodes(INNER), -1)]
    return blocks, walls
