
% HEAT_DB_CASE  科学计算端到端案例：瞬态热传导仿真 → 插件落库 → SQL 聚合/筛选
%               → 取回 → 出图。目的：把「用户不必再走 CSV 中转」做成可复跑的脚本。
%   判决： 最后一行 SCENARIO_OK；任何断言不过 → SCENARIO_FAILED 并非零退出。
Q = char(39);

load_plugin('sqlite');
fprintf('SCENVER %s\n', sqliteversion());

a = 1.0;
t_end = 0.02;
nxs = [21 41];
nts = [201 401];
errs = [0.0 0.0];
DATA = [];

for k = 1:2
    nx = nxs(k);
    nt = nts(k);
    dx = 1.0 / (nx - 1);
    dt = t_end / (nt - 1);
    r = a * dt / (dx * dx);
    assert(r <= 0.5, 'FTCS 不稳定：r 超过 0.5');

    x = linspace(0, 1, nx);
    U = sin(pi * x);
    ctr = zeros(nt, 1);
    mxv = zeros(nt, 1);
    erv = zeros(nt, 1);
    ttv = zeros(nt, 1);

    for n = 1:nt
        t = (n - 1) * dt;
        Uex = sin(pi * x) * exp(-pi * pi * a * t);
        ctr(n) = U((nx + 1) / 2);
        mxv(n) = max(U);
        erv(n) = max(abs(U - Uex));
        ttv(n) = t;
        if n < nt
            Un = U;
            U(2:nx-1) = Un(2:nx-1) + r * (Un(3:nx) - 2 * Un(2:nx-1) + Un(1:nx-2));
        end
    end

    errs(k) = max(erv);
    fprintf('SCENMESH k=%d nx=%d nt=%d dx=%.6g dt=%.6g r=%.6g worst_err=%.6e\n', ...
        k, nx, nt, dx, dt, r, errs(k));

    if k == 2
        DATA = table(ttv, ctr, mxv, erv, ...
            'VariableNames', {'时间', '中心温度', '最高温度', '解析误差'});
    end
end

ratio = errs(1) / errs(2);
fprintf('SCENRATIO coarse_over_fine=%.6g\n', ratio);
assert(ratio > 1.2, '误差没随网格加密下降，仿真或解析解有一处是错的');

NROW = size(DATA, 1);
db = sqlite(':memory:', 'create');
[okDDL, infoDDL] = execute(db, ...
    'CREATE TABLE 仿真记录(时间 REAL, 中心温度 REAL, 最高温度 REAL, 解析误差 REAL)');
fprintf('SCENDDL ok=%s stmt=%s\n', num2str(okDDL), num2str(infoDDL.Statements));
assert(okDDL == 1, '建表失败');

W = sqlwrite(db, '仿真记录', DATA);
fprintf('SCENWRITE written=%d expected=%d\n', W, NROW);
assert(W == NROW, 'sqlwrite 报告的行数与表行数不符');

AGGSQL = ['SELECT COUNT(*) AS 行数, MAX(解析误差) AS 最坏误差, ', ...
    'AVG(中心温度) AS 平均中心温度, MIN(时间) AS 起, MAX(时间) AS 止 FROM 仿真记录'];
AGG = fetch(db, AGGSQL);
fprintf('SCENAGG rows=%d worst=%.6e avg_ctr=%.6f t=[%.6f,%.6f]\n', ...
    AGG.行数, AGG.最坏误差, AGG.平均中心温度, AGG.起, AGG.止);
assert(AGG.行数 == NROW, 'SQL 聚合的行数与落库行数不符');
assert(abs(AGG.最坏误差 - max(DATA.解析误差)) < 1e-12, 'SQL 的 MAX 与内存中的 max 不符');

SEL = fetch(db, ['SELECT 时间, 中心温度 FROM 仿真记录 WHERE 时间 <= ', Q, '0.01', Q, ...
    ' ORDER BY 时间 ASC']);
NH = size(SEL.时间, 1);
fprintf('SCENSEL first_half_rows=%d\n', NH);
assert(NH > 1, 'WHERE 筛选没取到行');

BACK = sqlread(db, '仿真记录');
assert(size(BACK.中心温度, 1) == NROW, 'sqlread 行数不符');
d_ct = max(abs(BACK.中心温度 - DATA.中心温度));
d_er = max(abs(BACK.解析误差 - DATA.解析误差));
fprintf('SCENROUND max_abs_diff_ctr=%.3e max_abs_diff_err=%.3e\n', d_ct, d_er);
assert(d_ct < 1e-12, '经库往返后中心温度列变了（无损性不成立）');
assert(d_er < 1e-12, '经库往返后误差列变了（无损性不成立）');

for i = 1:NROW
    fprintf('SCENROW %d %.6f %.12g %.12g\n', i, BACK.时间(i), BACK.中心温度(i), BACK.解析误差(i));
end
fprintf('SCENCURVE points=%d\n', NROW);

ONE = table(9.9, 1.0, 1.0, 1.0, 'VariableNames', {'时间', '中心温度', '最高温度', '解析误差'});
execute(db, 'BEGIN');
sqlwrite(db, '仿真记录', ONE);
commit(db);
CM1 = fetch(db, 'SELECT COUNT(*) AS c FROM 仿真记录');
assert(CM1.c == NROW + 1, '提交路径没把那一行留下来');

execute(db, 'BEGIN');
sqlwrite(db, '仿真记录', ONE);
rollback(db);
AFT = fetch(db, 'SELECT COUNT(*) AS c FROM 仿真记录');
fprintf('SCENTXN after_commit=%s after_rollback=%s 应为=%d\n', ...
    num2str(CM1.c), num2str(AFT.c), NROW + 1);
assert(AFT.c == NROW + 1, '回滚没把第二次插入撤销');
assert(isopen(db) == 1, '走完两条事务臂后连接应仍然有效');

execute(db, 'CREATE TABLE 时刻表(t DATE, ts DATETIME)');
execute(db, ['INSERT INTO 时刻表 VALUES (', Q, '2026-03-04', Q, ', ', ...
    Q, '2026-03-04 08:09:10', Q, ')']);
TT = fetch(db, 'SELECT t, ts FROM 时刻表', 'ConvertDatetime', true);
fprintf('SCENDT class_t=%s class_ts=%s val_t=%s val_ts=%s\n', ...
    class(TT.t), class(TT.ts), char(TT.t(1)), char(TT.ts(1)));
assert(strcmp(class(TT.ts), 'datetime'), 'DATETIME 列没落地成内核 datetime');
assert(strcmp(char(TT.ts(1)), '2026-03-04 08:09:10'), '落地后的时分秒被改写了');

close(db);
fprintf('SCENARIO_OK 网格 %d/%d 最坏误差 %.6e/%.6e 比值 %.6g 往返偏差 %.3e 行数 %d\n', ...
    nxs(1), nxs(2), errs(1), errs(2), ratio, d_ct, NROW);
