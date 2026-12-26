# MCP server

The game can run a small [MCP](https://modelcontextprotocol.io) server, with which AI assistants such as Claude read the state of the running game: "Which of my trains lose money?", "Where is a coal mine nobody serves?", "Why did my income fall last year?".

By default the assistant can only read. If you allow it, it can also build, operate your vehicles and spend the money of your company.

## Turning it on

In *Game options > Advanced > Network*:

| Setting | Default | |
| --- | --- | --- |
| MCP server for AI assistants | off | Starts and stops the server at once, also while playing. |
| Let AI assistants build and spend money | off | Allows the tools under [What the assistant can do](#what-the-assistant-can-do). |
| Port of the MCP server | 3990 | 1024 to 65535. If another program uses the port, the game shows an error; choose another one. |

In `openttd.cfg` these are `mcp_server`, `mcp_server_build` and `mcp_server_port` in the section `[gui]`. They are settings of this computer: they are not stored in savegames and not sent to other players.

Then connect the assistant to `http://127.0.0.1:3990/mcp`. For Claude Code:

    claude mcp add --transport http openttd http://127.0.0.1:3990/mcp

Two copies of the game on one computer need different ports.

## What the assistant can read

| Tool | |
| --- | --- |
| `get_game_info` | Name and address of the server when connected to one, date, map, currency and units of all other results, own company, economy settings. |
| `get_last_disconnect` | Why the connection to a server was lost, or why joining failed: reason, message, details, when, and how long the server had been silent. Since the game was started; also works in the main menu. |
| `list_companies`, `get_company` | Finances, performance rating, infrastructure and its cost, fees for sharing it. |
| `list_vehicles`, `get_vehicle` | Position, status, cargo, profit, years until the maximum age, average load; all units, orders, timetable, former owners, trips on car ferries. |
| `summarize_vehicles` | Numbers, profits, running costs, ages and loads of many vehicles, by company, type, cargo, model, group or status. |
| `list_order_lists` | One row for the vehicles which share orders: their ids, models, stations, cargo, profit and average load. |
| `get_many` | Several vehicles, stations and industries by their ids in one call. |
| `wait_for` | Waits until a vehicle goes on with an order, has unloaded or is in a depot, until there is enough money, or until a date, and tells the new state. |
| `list_groups` | Vehicle groups with their vehicles and profits, autoreplace rules, train templates and autorenew. |
| `list_train_templates` | Train templates with their engines and wagons, and the groups which use them. |
| `list_towns`, `get_town` | Population, growth, cargo, ratings of the companies, prices of what the authority offers. |
| `list_industries`, `get_industry` | Production, transported cargo, stockpiles and the months until they are full, the tiles which accept each cargo. |
| `list_industry_types`, `get_industry_chain` | What each type of industry makes; suppliers and customers of an industry, closest first. |
| `list_stations`, `get_station` | Waiting cargo and where it comes from, how full the storage is, ratings and what they consist of, links to other stations; production and price of overseas stations. |
| `list_links` | All connections between stations with usage, capacity and travel time. |
| `check_station_site` | What a station at a place would get and accept, before it is built. |
| `list_news` | News since the game was started or loaded. |
| `find_routes` | New routes for the whole map, ranked by an estimate of the yearly profit, with the vehicle to buy. With `include_infrastructure_cost` also what has to be built counts, and existing roads are used. |
| `find_road_path` | The way of road vehicles between two stops or tiles: length, distance which is paid, corners, owners, level crossings, one-way roads. When there is none: the cheapest missing pieces and their cost. |
| `evaluate_route` | Everything about one route for road vehicles: cargo there and back, trips, vehicles, income, all costs, profit, payback, and when the receiving industry is full. |
| `explain_train` | Why a train waits: signals, routing restrictions, slots and the trains in the way. |
| `list_slots`, `list_counters` | Slots and counters of routing restrictions and orders. |
| `list_departures` | Next departures and arrivals of a station. |
| `get_settings` | Settings of the game and of the own company; never those of the computer or the network. |
| `get_script_info` | Goals, story book and league tables of a game script. |
| `get_graph` | The data of the graph windows: operating profit, income, delivered cargo, performance, company value, growth, cargo payment rates, cargo of industries, towns and stations, inflation. |
| `calculate_cargo_payment` | Income of a delivery from amount, distance and speed, like the calculator of the Cargo Payment Rates window; compares all cargoes. Also between two stations or for the orders of a vehicle, with the tiles where it really loads. |
| `list_used_vehicles` | The used vehicles for sale: age, price, discount, reliability, former owners. |
| `get_tile`, `get_tiles` | Everything about a tile, or about each tile of an area of at most 1024 tiles. For a bus or truck stop also whether it is a drive-through stop, its direction and its design: the NewGRF, the class and the number in the class. Railway stations and waypoints have a design too. When the NewGRF is missing, its id is given with `missing`. `brief` results leave these fields out. |
| `list_station_designs` | The designs for bus and truck stops, railway stations and waypoints, from the game and from the NewGRFs: which stop types, forms and roads they allow, and whether the company can build them now. |
| `get_screenshot` | A picture of the map around a tile, as a PNG image in the result. It is drawn for the assistant only: the view of the player does not move, and windows are not in it. |
| `find_tiles`, `get_map_overview` | Search the whole map for tiles, also as rows such as `y=1776, x 921..1008`; a coarse map with terrain, heights and built-up areas. |
| `get_engine` | Everything about one vehicle model, also when it is not on sale yet or any more: whether and when it can be bought, the text of the purchase window, and all refits with capacity, length, running costs, weight and power. Some models have several refits for the same cargo, such as trams with 4, 9 or 15 wagons. |
| `list_refit_options` | The refits of an existing vehicle for one cargo, with the one it has now. |
| `list_cargoes`, `list_engines`, `list_subsidies`, `list_sectors` | Payment, vehicles which can be bought, subsidies, sectors. |

The lists of towns, industries, stations and vehicles can be limited to the surroundings of a tile (`near_x`, `near_y`,
`max_distance`), which also gives the distance to each. Towns, industries and subsidies can be limited to the sectors in
which the company of the player may build (`own_sectors_only`).

Long lists come in pages (`offset`, `limit`). For shorter results, `list_engines`, `list_vehicles`, `get_vehicle`, `get_company`,
`list_stations`, `get_station` and `get_industry` take the names of the wanted `fields`, or `brief` for the most important
ones.

The tools give the details of **all** companies, also in multiplayer, and more than the windows of the game show about competitors. All of this is already part of the game state which every client has.

## What the assistant can do

These tools need the setting *Let AI assistants build and spend money*. They act for the company of the player, with the same rules and prices as for a player. `join_last_game` needs it too, although it does not spend anything.

| Tool | |
| --- | --- |
| `estimate_cost` | What one of the other tools would cost and whether it is possible, without doing it, like holding Shift in the game. Also works while the setting is off. |
| `estimate_batch`, `execute_batch` | Several actions with one call. Later ones can use results of earlier ones, such as `$2.station_id`; the estimate assumes that what they need is there. Stops at the first error or at `max_cost`, and tells what was done. |
| `join_last_game` | Go back to the last server and to the own company there, like *Join Last* in the main menu, and wait until the player is in the game. Only from the main menu, so it never closes another game. |
| `change_loan` | Take or repay a loan. |
| `buy_vehicles`, `buy_used_vehicle` | Buy vehicles in a depot or hangar, with a refit if needed; `buy_vehicles` also takes the size of the refit (`refit_capacity` or `refit_subtype`). They stay there, stopped and without orders. |
| `clone_vehicle` | Buy more vehicles like an existing one of the own company, with the same size of the refit and shared or copied orders. |
| `add_orders`, `edit_order`, `delete_orders` | Orders to stations, waypoints and depots with everything they can have, such as loading by cargo, refits and car ferries; conditional orders with all conditions; orders which change slots and counters; labels. |
| `share_or_copy_orders`, `edit_order_list`, `skip_to_order` | Share, copy or insert the orders of another vehicle, if wanted only when a vehicle has unloaded; reverse or duplicate orders, add the way back; let vehicles go on with another order. |
| `replace_destination` | Another station, waypoint or depot in the orders of all vehicles. |
| `start_stop_vehicles`, `send_to_depot` | Start and stop vehicles; send them to a depot to stop, for a service or to be sold, or cancel that. |
| `sell_vehicles`, `refit_vehicles`, `arrange_train` | Sell and refit vehicles in a depot, move engines and wagons within and between trains. A refit keeps the size of the vehicle unless `refit_capacity` or `refit_subtype` chooses another one. |
| `create_group`, `edit_group`, `move_to_group`, `delete_group` | Vehicle groups, also inside each other, and which vehicles are in them. |
| `set_autoreplace` | Rules which replace one model by another, for a group, for vehicles without a group or for all. |
| `create_train_template`, `edit_train_template`, `delete_train_template` | Train templates, from a list of engines and wagons or from an existing train. |
| `use_train_template`, `buy_trains_from_template` | Rebuild the trains of a group like a template, buy new trains from it. |
| `edit_timetable`, `control_timetable` | Travel and wait times and speed limits of orders; start, fill, automate or clear a timetable, keep vehicles apart. |
| `create_dispatch_schedule`, `edit_dispatch_schedule`, `delete_dispatch_schedule` | Scheduled dispatch: departures at certain times, and the order which waits for them. Not tags and routes of departures. |
| `pay_town` | Advertising, road works, statues, new buildings, exclusive rights and bribes. |
| `rename` | Names of vehicles, groups, templates, stations, waypoints, depots, towns, the company and its president. |
| `build_road`, `build_rail`, `build_signals` | Straight roads and tram tracks, straight and diagonal railways with curves, signals along a railway. |
| `build_road_path` | A road with any number of corners. Every tile is tested first with everything the road needs there, corners included; when one is not possible, nothing is built or paid. Waits for a while when a vehicle is in the way. |
| `build_bridge`, `build_tunnel` | Bridges and tunnels for trains and road vehicles, aqueducts. The estimate lists the types of bridges and where a tunnel ends. |
| `build_waypoint`, `build_canal`, `build_lock` | Waypoints, buoys, canals and locks. |
| `remove_rail`, `remove_road`, `remove_signals`, `remove_station_part` | Remove exactly this, and nothing else on the same tiles. |
| `convert_rail`, `convert_road` | Change the type of railways, roads and tram tracks in an area. |
| `build_depot` | Depots for trains, road vehicles and ships. |
| `build_rail_station`, `build_road_stop`, `build_dock`, `build_airport` | Stations, on their own or as a part of an existing one. Stops, railway stations and waypoints take a `design` from `list_station_designs`, or `copy_design_from` with the tile of a station which already looks right. A design which does not allow the stop is an error; without one they get the default graphics. |
| `buy_land`, `clear_tiles`, `shape_land` | Buy, clear, raise, lower and level land. |
| `draw_plan`, `list_plans`, `remove_plan` | Draw lines, stops and depots on the map, so that you see a proposal before it costs anything. |

Autoreplace rules and train templates cost nothing when they are set, but each replacement later is paid by the company.

There is no undo. When an action consists of several commands (such as five vehicles) and one fails, the result tells what was done until then and why it stopped. Only `build_road_path` removes what it has already built, and nothing which was there before. Its result tells what was charged for building and for removing, and names the tiles if something could not be removed; trees and fields which were cleared do not come back.

## Multiplayer

The server runs in the game of a player: single player, a client, or the player who hosts a game. It works in the game of one player without the others having it, and does not change what is sent over the network: what an assistant builds is sent as the same commands as those of a player. Dedicated servers ignore the setting.

After a lost connection the MCP server keeps running in the main menu, so an assistant can look up the reason with `get_last_disconnect` and return with `join_last_game`. When the server asks for a password which the game does not remember, the player has to type it. When the server restarts, the game joins it again by itself, as spectator.

## Performance

While the setting is off, the game checks two variables per frame and does nothing else. While it is on, at most one tool runs per frame, and tools which read the whole map work for about 3 ms per frame until they are done.

## Security

* The server only listens on 127.0.0.1, so other computers cannot reach it.
* Requests of web pages (with an `Origin` or `Host` which is not this computer) are refused.
* There is no password: every program on this computer can read the game while the server is on, and build, sell and spend money while that is allowed.
* Names of companies, towns, stations and vehicles are written by players. An assistant reads them as part of the results, so in games with strangers think twice before you let it build.

## For developers

Streamable HTTP without sessions or server-sent events: each `POST /mcp` with a JSON-RPC message gets a JSON answer. Both the protocol versions with a handshake (2025-11-25 and older) and the one without (2026-07-28) are supported.

| File | |
| --- | --- |
| `src/mcp_server.cpp` | Sockets, called from `InputLoop()` once per frame. |
| `src/mcp_protocol.cpp` | HTTP and JSON-RPC, without any state of the game. |
| `src/mcp_tools.cpp` | List of tools, checks of arguments, tools about companies and the economy. |
| `src/mcp_tools_*.cpp` | The other tools; those which change the game are in `mcp_tools_batch.cpp`, `mcp_tools_build.cpp`, `mcp_tools_construction.cpp`, `mcp_tools_manage.cpp`, `mcp_tools_operate.cpp`, `mcp_tools_order.cpp`, `mcp_tools_plan.cpp`, `mcp_tools_road.cpp`, `mcp_tools_timetable.cpp` and `mcp_tools_town.cpp`. |
| `src/mcp_tools_design.cpp` | The looks of stations: the design of a tile, choosing one, `list_station_designs` and `get_screenshot`. |
| `src/mcp_tools_network.cpp`, `src/network/network_disconnect.cpp` | The tools about the connection to a server, and remembering why it was lost. |
| `src/mcp_action.cpp` | Tests and gives the commands of these tools, and waits for their results. |
| `src/mcp_path_search.h`, `src/mcp_batch.h` | Search for ways and references between the steps of a batch, without any state of the game. |

Tests: `src/tests/mcp_protocol.cpp`, and the scenarios `mcp_server*.py` and `mp_mcp_server*.py` of the [debug harness](debug_harness.md). `-d net=3` logs each call.
