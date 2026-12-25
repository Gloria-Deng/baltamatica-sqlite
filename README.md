<p align="right">
  <a href="README_zh.md">
    <img src="https://img.shields.io/badge/Language-%E4%B8%AD%E6%96%87-blue?style=for-the-badge" alt="Switch to Chinese">
  </a>
</p>

# SQLite for Baltamatica

This plugin enables saving Baltamatica simulation outputs directly into SQLite, filtering and aggregating them with SQL, and loading results back as a `table` for downstream plotting. The database engine wrapper is written in C11 and integrated into Baltamatica through the BEX interface. Scripts can query with `fetch`, write entire tables with `sqlwrite`, and group multi-step writes inside transactions.

## Quick Example

Store three simulation runs in an in-memory database and query the run with the smallest error:

```matlab
load_plugin('sqlite');
db = sqlite(':memory:', 'memory');
execute(db, 'CREATE TABLE runs (step REAL, err REAL)');

runs = table([0.1; 0.05; 0.025], [0.02; 0.006; 0.0015], ...
             'VariableNames', {'step', 'err'});
sqlwrite(db, 'runs', runs);
best = fetch(db, 'SELECT step, err FROM runs ORDER BY err LIMIT 1');
disp(best);
close(db);
```

To persist results across sessions, open the connection with `sqlite('science.db', 'create')`. Use `sqlread` to read a full table, `sqltables` and `sqlcolumns` to inspect schema metadata, and `begin`, `commit`, and `rollback` for batched transactional writes.

## Build & Installation

Requires Baltamatica 4.1 or newer SDK (including `include/bex/bex.h` and the BEX library) plus a C compiler. Run in Bash:

```sh
BALTAM_ROOT="/path/to/baltamatica" sh build/build.sh
```

The script places `main.dll` (Windows) or `main.so` (Linux) alongside the plugin manifest into `dist/sqlite/`. Copy the entire `sqlite` folder into Baltamatica's `plugins/` directory, then call `load_plugin('sqlite')`. You can also build with [`CMakeLists.txt`](CMakeLists.txt); during installation, place the shared library and the repository root `config.json` together inside the same `sqlite` directory.

## Runnable Examples

- [Heat conduction](examples/heat_db_case.m): writes simulation outputs, queries slices by condition, and plots results.
- [Parameter sweep](examples/sweep_archive_case.m): archives solver runs and aggregates metrics with SQL.
- [Wuhan weather data](examples/realdata_case.m): ingests 2019 daily NOAA observations into SQLite, aggregates by month, and cross-checks against in-memory computation. [Data source](data/SOURCE.md)
- [100k-row read/write benchmark](examples/perf_compare_case.m): compares SQLite and CSV on identical input data.

Database core logic lives in [`src/db_core.c`](src/db_core.c), and the BEX binding lives in [`src/sqlite_plugin.c`](src/sqlite_plugin.c). [`tests/`](tests/) contains both C engine tests and Baltamatica script tests. [MIT License](LICENSE) · [Vendored SQLite source](third_party/sqlite/VENDOR_MANIFEST.txt)
