# MCP server

The game can run a small [MCP](https://modelcontextprotocol.io) server, with which AI assistants such as Claude read the state of the running game: "Which of my trains lose money?", "Where is a coal mine nobody serves?", "Why did my income fall last year?".

The assistant can only read. Nothing in the game can be changed through the server.

## Turning it on

In *Game options > Advanced > Network*:

| Setting | Default | |
| --- | --- | --- |
| MCP server for AI assistants | off | Starts and stops the server at once, also while playing. |
| Port of the MCP server | 3990 | 1024 to 65535. If another program uses the port, the game shows an error; choose another one. |

In `openttd.cfg` these are `mcp_server` and `mcp_server_port` in the section `[gui]`. They are settings of this computer: they are not stored in savegames and not sent to other players.

Then connect the assistant to `http://127.0.0.1:3990/mcp`. For Claude Code:

    claude mcp add --transport http openttd http://127.0.0.1:3990/mcp

Two copies of the game on one computer need different ports.

## What the assistant can read

| Tool | |
| --- | --- |
| `get_game_info` | Date, map, currency and units of all other results, own company, economy settings. |
| `list_companies`, `get_company` | Finances, performance rating, infrastructure and its cost, fees for sharing it. |
| `list_vehicles`, `get_vehicle` | Position, status, cargo, profit, years until the maximum age, average load; all units, orders, timetable, former owners, trips on car ferries. |
| `summarize_vehicles` | Numbers, profits, running costs, ages and loads of many vehicles, by company, type, cargo, model, group or status. |
| `list_groups` | Vehicle groups with their vehicles and profits, autoreplace rules, train templates and autorenew. |
| `list_towns`, `get_town` | Population, growth, cargo, ratings of the companies, prices of what the authority offers. |
| `list_industries`, `get_industry` | Production, transported cargo, stockpiles. |
| `list_industry_types`, `get_industry_chain` | What each type of industry makes; suppliers and customers of an industry, closest first. |
| `list_stations`, `get_station` | Waiting cargo and where it comes from, how full the storage is, ratings and what they consist of, links to other stations; production and price of overseas stations. |
| `list_links` | All connections between stations with usage, capacity and travel time. |
| `check_station_site` | What a station at a place would get and accept, before it is built. |
| `list_news` | News since the game was started or loaded. |
| `find_routes` | New routes for the whole map, ranked by an estimate of the yearly profit, with the vehicle to buy. |
| `explain_train` | Why a train waits: signals, routing restrictions, slots and the trains in the way. |
| `list_slots`, `list_counters` | Slots and counters of routing restrictions. |
| `list_departures` | Next departures and arrivals of a station. |
| `get_settings` | Settings of the game and of the own company; never those of the computer or the network. |
| `get_script_info` | Goals, story book and league tables of a game script. |
| `get_graph` | The data of the graph windows: operating profit, income, delivered cargo, performance, company value, growth, cargo payment rates, cargo of industries, towns and stations, inflation. |
| `calculate_cargo_payment` | Income of a delivery from amount, distance and speed, like the calculator of the Cargo Payment Rates window; compares all cargoes. |
| `list_used_vehicles` | The used vehicles for sale: age, price, discount, reliability, former owners. |
| `get_tile`, `get_tiles` | Everything about a tile, or about each tile of an area of at most 1024 tiles. |
| `find_tiles`, `get_map_overview` | Search the whole map for tiles; a coarse map with terrain, heights and built-up areas. |
| `list_cargoes`, `list_engines`, `list_subsidies`, `list_sectors` | Payment, vehicles which can be bought, subsidies, sectors. |

The lists of towns, industries, stations and vehicles can be limited to the surroundings of a tile (`near_x`, `near_y`,
`max_distance`), which also gives the distance to each. Towns, industries and subsidies can be limited to the sectors in
which the company of the player may build (`own_sectors_only`).

Long lists come in pages (`offset`, `limit`).

The tools give the details of **all** companies, also in multiplayer, and more than the windows of the game show about competitors. All of this is already part of the game state which every client has.

## Multiplayer

The server runs in the game of a player: single player, a client, or the player who hosts a game. It works in the game of one player without the others having it, and does not change what is sent over the network. Dedicated servers ignore the setting.

## Performance

While the setting is off, the game checks two variables per frame and does nothing else. While it is on, at most one tool runs per frame, and tools which read the whole map work for about 3 ms per frame until they are done.

## Security

* The server only listens on 127.0.0.1, so other computers cannot reach it.
* Requests of web pages (with an `Origin` or `Host` which is not this computer) are refused.
* There is no password: every program on this computer can read the game while the server is on.
* Names of companies, towns, stations and vehicles are written by players. An assistant reads them as part of the results.

## For developers

Streamable HTTP without sessions or server-sent events: each `POST /mcp` with a JSON-RPC message gets a JSON answer. Both the protocol versions with a handshake (2025-11-25 and older) and the one without (2026-07-28) are supported.

| File | |
| --- | --- |
| `src/mcp_server.cpp` | Sockets, called from `InputLoop()` once per frame. |
| `src/mcp_protocol.cpp` | HTTP and JSON-RPC, without any state of the game. |
| `src/mcp_tools.cpp` | List of tools, checks of arguments, tools about companies and the economy. |
| `src/mcp_tools_*.cpp` | The other tools. |

Tests: `src/tests/mcp_protocol.cpp`, and the scenarios `mcp_server*.py` and `mp_mcp_server.py` of the [debug harness](debug_harness.md). `-d net=3` logs each call.
