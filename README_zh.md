<p align="right">
  <a href="README.md">
    <img src="https://img.shields.io/badge/Language-English-blue?style=for-the-badge" alt="Switch to English">
  </a>
</p>

# SQLite for 北太天元

我写这个插件，是为了让北太天元里的仿真结果可以直接存进 SQLite，再用 SQL 筛选、汇总，或者读回一张 `table` 继续画图。底层用 C11 实现数据库读写，上层通过 BEX 接入北太天元。脚本里用 `fetch` 查数据、用 `sqlwrite` 写整表，也可以用事务把多步写入放在一起。

## 一个小例子

下面把三组计算结果存到内存数据库，然后取出误差最小的一组：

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

要把结果保留到下次使用，把连接改为 `sqlite('science.db', 'create')`。查整张表用 `sqlread`，查表和列用 `sqltables`、`sqlcolumns`。需要批量写入时，可以用 `begin`、`commit` 和 `rollback`。

## 构建与安装

准备北太天元 4.1 或更新版本的 SDK（含 `include/bex/bex.h` 和 BEX 库）以及 C 编译器。在 Bash 下执行：

```sh
BALTAM_ROOT="/path/to/baltamatica" sh build/build.sh
```

脚本把 `main.dll`（Windows）或 `main.so`（Linux）与插件配置放入 `dist/sqlite/`。将整个 `sqlite` 目录复制到北太天元的 `plugins/` 下，然后执行 `load_plugin('sqlite')`。也可以使用 [`CMakeLists.txt`](CMakeLists.txt) 编译，安装时将动态库和仓库根目录的 `config.json` 放进同一个 `sqlite` 目录。

## 可以直接看的例子

- [热传导](examples/heat_db_case.m)演示如何写入模拟结果、按条件取数并画图。
- [参数扫描](examples/sweep_archive_case.m)演示如何保存求解结果并用 SQL 汇总。
- [武汉气象数据](examples/realdata_case.m)将 NOAA 的 2019 年逐日观测写入库，再按月份聚合，并与内存中的计算对照。[数据来源](data/SOURCE.md)
- [十万行读写对比](examples/perf_compare_case.m)在相同输入上比较 SQLite 和 CSV。

数据库逻辑在 [`src/db_core.c`](src/db_core.c)，BEX 接口在 [`src/sqlite_plugin.c`](src/sqlite_plugin.c)。[`tests/`](tests/) 有 C 引擎测试和北太天元脚本测试。[MIT 许可](LICENSE) · [内置 SQLite 来源](third_party/sqlite/VENDOR_MANIFEST.txt)
