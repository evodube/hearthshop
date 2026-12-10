# Hearthshop

Run your own shop in Skyrim Special Edition: buy a shop, furnish it, stock the shelves, open for
business, and watch the town come in. An SKSE plugin (CommonLibSSE-NG) with a generated plugin (`Hearthshop.esp`).
One DLL for SE 1.5.97, AE 1.6.x and 1.7.x, Steam and GOG. No VR.

## What's in the first pass

- **Six interior shops**: General Goods, Alchemy, Jewelry, Clothing, Blacksmith, Tavern. Each is a vanilla shop's
  building put down where you look (outdoors), with a room of its own inside: the shell of a vanilla shop (walls,
  floors, beams, lights, navmesh), empty, for you to furnish. One of each.
- **Full furnishing** from the ledger's Furnish page (inside your shop or in its yard): shelves, displays, counters,
  tables, seats, storage and decor from a catalog of the game's own meshes. Place, move, turn (Shift + wheel or arrows), push further or nearer (wheel) and
  remove; open the ledger while looking at a piece to go straight to it.
- **Shelves show what's in them**: every shelf, display, counter and table is a container. Put goods in like any
  container; copies are laid out on its boards (found by sampling the shelf's own collision, so any mesh works) and
  can't be taken or knocked off.
- **Customers while you're there**: when the shop is open, people from the town who aren't on a quest come in
  (taken from the street out of sight; the door swings open as they enter), walk round the shelves, buy what takes
  their fancy, pay at the counter and go back to where they were.
- **Trade while you're away**: simulated hour by hour from the shop's kind, reputation, prices, stock and town.
- **The ledger** (F7), the one menu and the one key: buy shops, furnish them, change settings and keys, open and close, set prices (with the town's fair price), see reputation, empty the
  till (at the shop), stock by kind, best sellers and the day book. Rent and taxes (50 gold a day) come out of the till daily.
- **Hearthhub** (optional, [evodube/hearthhub](https://github.com/evodube/hearthhub)): with it installed, the ledger joins its launcher (one key for all of evodube's menus) and F7 stops opening the ledger (it still closes it and cancels placing) until Hearthshop is unticked in Hearthhub's settings.

Later: employees, events (thieves, big orders, rivals, festivals), expansion and chains, per-item prices,
auto-restock rules.

## Furniture and the navmesh

Skyrim's navmesh is baked into a cell and can't change at runtime, so moved furniture would leave NPCs walking into
it. Hearthshop samples the room's floor (one ray down per 24-unit cell) into its own walk grid every time the layout
changes, and customers walk the grid's path one straight leg at a time (`Actor.PathToReference` to a marker), stand
in front of a piece rather than in it, and get nudged out of sight if they ever stick. The Furnish page warns
when the layout leaves no way from the door to the counter or the shelves.

## Layout

```
src/sim/       the economy and the walk grid: plain C++, tested on their own (tests/shop_test.cpp)
src/plugin/    the SKSE plugin
  Shops        what you own, the door, trade while you're away, the co-save
  Customers    the people who come in, the walk grid sampling
  Display      laying a container's goods out on it
  Placement    putting things down (shops, furniture)
  Ledger       the ledger (ImGui, parchment): business, furnishing, settings
  Overlay, Ui  the ImGui layer and its look (from Hearthcooking)
tools/         make_esp.py builds Hearthshop.esp and src/plugin/EspIds.h from Skyrim.esm (picks.json says what)
```

## Building the plugin (.esp)

`Hearthshop.esp` is generated from the game's own `Skyrim.esm`, so it uses the real shop shells, buildings and
furniture:

```
python tools/make_esp.py --esm "<Skyrim>/Data/Skyrim.esm" --list   # what picks.json matches
python tools/make_esp.py --esm "<Skyrim>/Data/Skyrim.esm"          # writes Hearthshop.esp and src/plugin/EspIds.h
```

Until that has run, the DLL builds but there's nothing to buy (the ledger says so).

## Building the DLL

GitHub Actions compiles every push and runs the tests; *Actions > build > Run workflow* publishes the package to
the `dist` branch. Build logs go to the `ci-logs` branch.

## License

GPL-3.0 (LICENSE.txt).
