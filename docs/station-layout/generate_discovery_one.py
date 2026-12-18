"""Generate the Discovery One scene from the room graph and the radial-gravity ring."""

import json
import math
from collections import defaultdict

import generate_gravity_ring as ring
import station_graph
from hub_wiring import CABLE, door_cells, wire_network
from station_blueprint import (
    CELLS_PER_M, DOOR_HEIGHT_CELLS, DOOR_WIDTH_CELLS, LAMP, SLAB_CELLS, block, dock_entry,
    grid_entry, wall_opening, wall_segment, write_blueprint,
)

SCENE = "discovery-one"
VESTIBULES = (("centrifuge-airlock", 1), ("port-centrifuge", -1))
RING_GRID = 1
RING_YAW = 90.0
RING_AXIS_HEIGHT = 8
DOCK_DOOR = "WallDoor"
TRANSITION_LEAD_IN_CELLS = 3
RING_OVERLAP_CELLS = 6
SPINE_HELIX = "spine-helix"
TWIST_STEPS = 32
SPINE_CHAMFER_CELLS = 4
SPINE_PANEL_RUN = 32
PANORAMIC_SILL = 2
ROBOT_HATCH_WIDTH = 12
AIRLOCK_CONTROLLER = "AirlockControllerWithoutEqualization"


def stitch_junctions(walls):
    """Extend each orthogonal T-joint to the through wall's inner face and split that wall at the junction."""
    starts = [tuple(wall["node_a"][axis] for axis in "xyz") for wall in walls]
    ends = [tuple(wall["node_b"][axis] for axis in "xyz") for wall in walls]
    axes = [int(a[0] == b[0]) for a, b in zip(starts, ends)]
    cuts = defaultdict(set)
    extensions = {}
    for i, (start, end, axis) in enumerate(zip(starts, ends, axes)):
        across = 1 - axis
        for node, step in ((start, -1), (end, 1)):
            if any(j != i and node in (a, b) for j, (a, b) in enumerate(zip(starts, ends))):
                continue
            for j, (a, b, along) in enumerate(zip(starts, ends, axes)):
                if (along == across and a[2] == node[2] and a[across] < node[across] < b[across]
                        and a[axis] == node[axis] + step and walls[j]["thickness"] == -step):
                    extensions[i, node] = a[axis]
                    cuts[j].add(node[across])
                    break

    for i, (wall, start, end, axis) in enumerate(zip(walls, starts, ends, axes)):
        points = [extensions.get((i, start), start[axis]), *sorted(cuts[i]), extensions.get((i, end), end[axis])]
        for low, high in zip(points, points[1:]):
            a, b = list(start), list(end)
            a[axis], b[axis] = low, high
            openings = []
            for opening in wall.get("openings", ()):
                position = start[axis] + opening["offset"]
                if low <= position < high:
                    if position == low or position + opening["width"] >= high:
                        raise ValueError(f"T-junction crowds a doorway in the wall at {start}")
                    openings.append({**opening, "offset": position - low})
            yield wall_segment(a, b, wall["thickness"], wall["length_a"], openings=openings)


def add_hatch(walls, axis, line, start, z, width, kind, height=DOOR_HEIGHT_CELLS, sill=0):
    along = 1 - axis
    across_key, along_key = "xy"[axis], "xy"[along]
    wall = next(w for w in walls if w["node_a"][across_key] == w["node_b"][across_key] == line
                and w["node_a"]["z"] == z and w["node_a"][along_key] < start
                and start + width < w["node_b"][along_key])
    wall.setdefault("openings", []).append(wall_opening(start - wall["node_a"][along_key],
                                                       width, height, kind, sill))


def add_eva_airlock(room, axis, side, blocks, walls, width=DOOR_WIDTH_CELLS):
    lows = (room.x, room.y)
    sizes = (room.w, room.d)
    along = 1 - axis
    line = lows[axis] + (sizes[axis] - 1 if side > 0 else 1)
    start = lows[along] + (sizes[along] - width) // 2
    z = room.z + SLAB_CELLS
    add_hatch(walls, axis, line, start, z, width, "Door")
    reactor = (room.x + 1, room.y + 1, z)
    controller = (reactor[0] + 4, reactor[1], z)
    blocks.extend((block("Reactor", reactor, (4, 4, 4)), block(AIRLOCK_CONTROLLER, controller, (1, 1, 1))))
    # Hazard stripes above the doors mark the EVA route from the compartment and inside the chamber.
    approach = lows[axis] + sizes[axis] if side < 0 else lows[axis] - 1
    inner_face = lows[axis] + (1 if side < 0 else sizes[axis] - 2)
    orientation = "FacePosYUpPosZ" if axis == 0 else "FacePosXUpPosZ"
    for location in (approach, inner_face):
        marker = [0, 0, z + DOOR_HEIGHT_CELLS]
        marker[axis], marker[along] = location, start
        blocks.append(block("WallHazard", marker, (width, 1, 2), orientation))


def transition_zones(room, dock_x, side):
    y0, y1 = sorted((side * room.y, side * (room.y + room.d)))
    ring_start = room.x + TRANSITION_LEAD_IN_CELLS
    width = (dock_x - ring_start) / (2 * CELLS_PER_M)
    down = [(room.x, y0), (dock_x, y0), (dock_x, y1), (room.x, y1)]
    # Continue the floor normal at the hatch into the ring, where the radial wedges gradually take over.
    turn = [(ring_start, y0), (dock_x + RING_OVERLAP_CELLS, y0),
            (dock_x + RING_OVERLAP_CELLS, ring.OUTER), (dock_x, y1), (ring_start, y1)]
    for outline, gravity in ((down, (0, 0, -ring.ACCELERATION)),
                             (turn, (0, side * ring.ACCELERATION, 0))):
        yield {
            "origin": {"x": 0, "y": 0, "z": room.z / CELLS_PER_M},
            "footprint": [{"x": x / CELLS_PER_M, "y": side * y / CELLS_PER_M} for x, y in outline],
            "height": (room.props["height"] + 2 * SLAB_CELLS) / CELLS_PER_M,
            "transition_width": width,
            "gravity": dict(zip("xyz", gravity)),
        }


def dock_centrifuge(rooms, blocks, walls):
    vestibule = rooms[VESTIBULES[0][0]]
    wall_x = vestibule.x + vestibule.w - 1
    door_span = DOOR_HEIGHT_CELLS
    door_size = (door_span, door_span, SLAB_CELLS)
    middle = door_span // 2

    # With yaw and roll both 90 degrees, ring X/Y/Z become world Y/Z/X.
    origin = (wall_x + 1, -ring.CENTER, vestibule.z + RING_AXIS_HEIGHT - ring.CENTER)
    hatches, doors, docks = [], [], []
    zones = [ring.gravity_zone(i * ring.STEP, origin, RING_YAW) for i in range(ring.SIDES)]
    for name, side in VESTIBULES:
        room = rooms[name]
        door_y = ring.OUTER - door_span if side > 0 else -ring.OUTER
        door_z = room.z + SLAB_CELLS
        add_hatch(walls, 0, wall_x, door_y, door_z, door_span, "Passage")
        # Dock door pairing selects its lead by name. Keep the vestibule doors first.
        blocks.insert(0, block(DOCK_DOOR, (wall_x, door_y, door_z), door_size, "FacePosYUpPosX"))
        hatch_x, hatch_y = door_y - origin[1], door_z - origin[2]
        hatches.append((hatch_x, hatch_y, door_span, door_span))
        orientation = "FacePosYUpPosZ" if side > 0 else "FaceNegYUpPosZ"
        doors.append(block(DOCK_DOOR, (hatch_x, hatch_y, 0), door_size, orientation))
        docks.append(dock_entry(0, (wall_x - 1, door_y + middle, door_z + middle),
                                RING_GRID, (hatch_x + middle, hatch_y + middle, SLAB_CELLS)))
        zones.extend(transition_zones(room, origin[0], side))

    ring_blocks, ring_walls = ring.ring_geometry(hatches)
    grid = grid_entry(RING_GRID, ring_blocks + doors, ring_walls, origin,
                      yaw_degrees=RING_YAW, roll_degrees=ring.ROLL_DEGREES)
    return grid, docks, zones


def add_bridge_windows(room, walls):
    height = room.props["height"] - 2 * PANORAMIC_SILL
    add_hatch(walls, 0, room.x + 1, room.y + 3, room.z + SLAB_CELLS,
              room.d - 6, "Window", height, PANORAMIC_SILL)
    for y in (room.y + 1, room.ys[1] - 1):
        add_hatch(walls, 1, y, room.x + 3, room.z + SLAB_CELLS,
                  room.w - 6, "Window", height, PANORAMIC_SILL)


def twist_spine(room, blocks, walls):
    start, end = room.x + 1, room.xs[1] - 1
    bottom = room.z + SLAB_CELLS
    top = bottom + room.props["height"]
    sides = (room.y + 1, room.ys[1] - 1)
    stations = [round(start + i * (end - start) / TWIST_STEPS) for i in range(TWIST_STEPS + 1)]
    angles = [i * math.tau / TWIST_STEPS for i in range(TWIST_STEPS + 1)]

    for wall in walls:
        a, b = wall["node_a"], wall["node_b"]
        if a["x"] != start or b["x"] != end or a["y"] != b["y"] or a["y"] not in sides:
            continue
        wall["openings"] = [
            wall_opening(x - start + 2, min(x + SPINE_PANEL_RUN, end) - x - 4,
                         top - bottom - 2 * SPINE_CHAMFER_CELLS, "Window", SPINE_CHAMFER_CELLS)
            for x in range(start, end - 4, SPINE_PANEL_RUN)
        ]

    # The hull stays sealed behind the four straight chamfers. The central side faces carry the windows.
    for y, inward_y in zip(sides, (1, -1)):
        for z, inward_z in ((bottom, 1), (top, -1)):
            for x in range(start + 1, end - 1, SPINE_PANEL_RUN):
                next_x = min(x + SPINE_PANEL_RUN, end - 1)
                a = (x, y + inward_y * SPINE_CHAMFER_CELLS, z + inward_z)
                b = (next_x, *a[1:])
                c = (next_x, y + inward_y, z + inward_z * SPINE_CHAMFER_CELLS)
                d = (x, *c[1:])
                corners = (a, b, c, d) if inward_y == inward_z else (d, c, b, a)
                a, b, c, d = corners
                for triangle in ((a, b, c), (a, c, d)):
                    blocks.append({"panel_outline": [dict(zip("xyz", corner)) for corner in triangle],
                                   "panel_outward": True})

    zones = []
    for i, angle in enumerate(angles):
        low = stations[i - 1] if i else room.x
        high = stations[i + 1] if i < TWIST_STEPS else room.xs[1]
        outline = [(low, room.y), (high, room.y), (high, room.ys[1]), (low, room.ys[1])]
        zones.append({
            "footprint": [{"x": x / CELLS_PER_M, "y": y / CELLS_PER_M} for x, y in outline],
            "height": (room.props["height"] + 2 * SLAB_CELLS) / CELLS_PER_M,
            "transition_width": (high - low) / (2 * CELLS_PER_M),
            "gravity": {"x": 0, "y": ring.ACCELERATION * math.sin(angle),
                        "z": -ring.ACCELERATION * math.cos(angle)},
        })
    return zones


def split_cables(conduits):
    limit = json.loads((ring.STATION / "palette.json").read_text(encoding="utf-8"))["max_size_cells"]
    for run in conduits:
        axis = run["axis"].lower()
        for offset in range(0, run["length"], limit):
            cell = {**run["cell"], axis: run["cell"][axis] + offset}
            yield {**run, "cell": cell, "length": min(limit, run["length"] - offset)}


def main():
    graph = json.loads((ring.STATION / "graph" / f"{SCENE}.json").read_text(encoding="utf-8"))
    schema = station_graph.load_properties()
    blocks, walls = station_graph.build(graph, schema)
    rooms, _ = station_graph.parse(graph, schema)
    grid, docks, zones = dock_centrifuge(rooms, blocks, walls)
    add_eva_airlock(rooms["eva-airlock"], 1, -1, blocks, walls)
    add_eva_airlock(rooms["aft-eva-airlock"], 0, 1, blocks, walls)
    add_eva_airlock(rooms["robot-airlock"], 0, -1, blocks, walls, ROBOT_HATCH_WIDTH)
    add_bridge_windows(rooms["bridge"], walls)
    twist_zones = twist_spine(rooms[SPINE_HELIX], blocks, walls)
    terminals = {LAMP, DOCK_DOOR, "Reactor", AIRLOCK_CONTROLLER}
    main_points = door_cells(walls) + [tuple(dock["a_cell"].values()) for dock in docks]
    ring_points = [tuple(dock["b_cell"].values()) for dock in docks]
    conduits = wire_network(0, CABLE, [block for block in blocks if "primitive" in block], terminals, main_points)
    conduits += wire_network(RING_GRID, CABLE, [block for block in grid["blocks"] if "primitive" in block],
                             terminals, ring_points)
    write_blueprint(ring.STATION / "blueprints" / f"{SCENE}.json", blocks, stitch_junctions(walls),
                    grids=[grid], docks=docks, conduits=split_cables(conduits), gravity_zones=zones + twist_zones)


if __name__ == "__main__":
    main()
