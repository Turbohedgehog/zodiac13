# blender

Everything for modelling in Blender via blender-mcp.

- `.uv/` — uv cache and Python 3.12 for the MCP server (ignored by git; the default cache fails on Windows with pywin32 error 32).
- `export/` — models exported from Blender (`.glb`/`.fbx`).
- The project root contains the [Blender MCP server config](../.mcp.json). If your MCP client uses a different config format, copy the `blender` server command, arguments and environment into that client’s configuration. Set the two `UV_*` paths to this checkout. In Blender, open the BlenderMCP panel with `N` and connect using its **Connect to Claude** button.
