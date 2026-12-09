"""Build the vertical gravity test ring from its room graph."""

import json
from pathlib import Path

from station_blueprint import CELLS_PER_M, SPAWN_CELLS, SPAWN_POINT, block, grid_entry, write_blueprint
from station_graph import build

STATION = Path(__file__).resolve().parents[2] / "assets" / "station"
SCENE = "Discovery One"
ACCELERATION = 9.81
TRANSITION_WIDTH = 2.0
ROLL_DEGREES = 90.0


def gravity_zone(rectangle, acceleration, depth):
    x0, y0, x1, y1 = rectangle
    return {
        "footprint": [{"x": x, "y": y} for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1))],
        "roll_degrees": ROLL_DEGREES,
        "height": depth,
        "transition_width": TRANSITION_WIDTH,
        "gravity": dict(zip("xyz", acceleration)),
    }


def main():
    graph = json.loads((STATION / "graph" / f"{SCENE}.json").read_text(encoding="utf-8"))
    blocks, walls = build(graph)
    boxes = {room["id"]: room["box"] for room in graph["nodes"]}
    width = (boxes["lower"]["x"] + boxes["lower"]["w"]) / CELLS_PER_M
    height = (boxes["upper"]["y"] + boxes["upper"]["d"]) / CELLS_PER_M
    depth = max(entry["cell"]["z"] + entry["size"]["z"] for entry in blocks) / CELLS_PER_M

    lower_seam = boxes["right"]["y"] / CELLS_PER_M
    upper_seam = boxes["upper"]["y"] / CELLS_PER_M
    left_inner = boxes["left"]["w"] / CELLS_PER_M
    right_inner = boxes["right"]["x"] / CELLS_PER_M
    zones = [
        gravity_zone((0, 0, width, lower_seam + TRANSITION_WIDTH), (0, 0, -ACCELERATION), depth),
        gravity_zone((right_inner - TRANSITION_WIDTH, lower_seam - TRANSITION_WIDTH,
                      width, upper_seam + TRANSITION_WIDTH), (ACCELERATION, 0, 0), depth),
        gravity_zone((0, upper_seam - TRANSITION_WIDTH, width, height), (0, 0, ACCELERATION), depth),
        gravity_zone((0, lower_seam - TRANSITION_WIDTH, left_inner + TRANSITION_WIDTH,
                      upper_seam + TRANSITION_WIDTH), (-ACCELERATION, 0, 0), depth),
    ]

    # Spawn markers use world axes. The ring's local Z runs along world -Y.
    spawn_x = boxes["lower"]["x"] + (boxes["lower"]["w"] - SPAWN_CELLS) // 2
    spawn_y = -(round(depth * CELLS_PER_M) + SPAWN_CELLS) // 2
    spawn = block(SPAWN_POINT, (spawn_x, spawn_y, 1), (SPAWN_CELLS, SPAWN_CELLS, 1))
    ring = grid_entry(1, blocks, walls, roll_degrees=ROLL_DEGREES)
    write_blueprint(STATION / "blueprints" / f"{SCENE}.json", [spawn], grids=[ring], gravity_zones=zones)


if __name__ == "__main__":
    main()
