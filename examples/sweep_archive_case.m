
% SWEEP_ARCHIVE_CASE  第二个科学计算场景：求解器**参数扫描**结果的落库、聚合与拟合。
%   判决： 最后一行 SWEEP_OK；任何断言不过 -> SWEEP_FAILED 并非零退出。
Q = char(39);
NX = 41;
NT = 201;
AV = [0.5 1.0 1.5 2.0];
TE = [0.005 0.01 0.02];

load_plugin('sqlite');
fprintf('SWEEPVER %s\n', sqliteversion());

dx = 1.0 / (NX - 1);
n_runs = numel(AV) * numel(TE);
A = zeros(n_runs, 1);
TEND = zeros(n_runs, 1);
NXX = zeros(n_runs, 1);
NTT = zeros(n_runs, 1);
RR = zeros(n_runs, 1);
WERR = zeros(n_runs, 1);
MCTR = zeros(n_runs, 1);
HALF = fix(NT / 2);
rid = 0;
for ia = 1:numel(AV)
    for it = 1:numel(TE)
        a = AV(ia);
        t_end = TE(it);
        dt = t_end / (NT - 1);
        r = a * dt / (dx * dx);
        assert(r <= 0.5, '扫描点落在显式格式的稳定域外，这一档不该进表');
        x = linspace(0, 1, NX);
        U = sin(pi * x);
        s_ctr = 0.0;
        w_err = 0.0;
        for n = 1:NT
            t = (n - 1) * dt;
            if n <= HALF
                s_ctr = s_ctr + U((NX + 1) / 2);
            end
            e = max(abs(U - sin(pi * x) * exp(-pi * pi * a * t)));
            if e > w_err
                w_err = e;
            end
            if n < NT
                Un = U;
                U(2:NX-1) = Un(2:NX-1) + r * (Un(3:NX) - 2 * Un(2:NX-1) + Un(1:NX-2));
            end
        end
        rid = rid + 1;
        A(rid) = a; TEND(rid) = t_end; NXX(rid) = NX; NTT(rid) = NT;
        RR(rid) = r; WERR(rid) = w_err; MCTR(rid) = s_ctr / HALF;
        fprintf('SWEEPROW id=%d a=%.4g t_end=%.4g nx=%d nt=%d r=%.6g worst_err=%.6e ctr_avg=%.8f\n', ...
            rid, a, t_end, NX, NT, r, w_err, MCTR(rid));
    end
end
assert(rid == n_runs, '扫描点数与预期不符');

SW = table((1:n_runs)', A, TEND, NXX, NTT, RR, WERR, MCTR, ...
    'VariableNames', {'run_id', 'a', 't_end', 'nx', 'nt', 'r', 'worst_err', 'ctr_avg'});

R_FIX = 0.25;
a_ref = 1.0;
T_REF = 0.02;
NXS = [21; 41; 81];
errs = zeros(3, 1);
dxe = zeros(3, 1);
dte = zeros(3, 1);
nts = zeros(3, 1);
for k = 1:3
    nx = NXS(k);
    dxe(k) = 1.0 / (nx - 1);
    dt_nom = R_FIX * dxe(k) * dxe(k) / a_ref;
    nt = round(T_REF / dt_nom) + 1;
    assert(nt >= 2, '加密档的步数算出来不足 2，dt 或 t_end 有一处是错的');
    dte(k) = T_REF / (nt - 1);
    nts(k) = nt;
    r = a_ref * dte(k) / (dxe(k) * dxe(k));
    assert(r <= 0.5, '加密档的 r 超出显式格式稳定域');
    x = linspace(0, 1, nx);
    U = sin(pi * x);
    w = 0.0;
    for n = 1:nt
        t = (n - 1) * dte(k);
        e = max(abs(U - sin(pi * x) * exp(-pi * pi * a_ref * t)));
        if e > w
            w = e;
        end
        if n < nt
            Un = U;
            U(2:nx-1) = Un(2:nx-1) + r * (Un(3:nx) - 2 * Un(2:nx-1) + Un(1:nx-2));
        end
    end
    errs(k) = w;
    fprintf('SWEEPREF k=%d nx=%d nt=%d dx=%.6g dt=%.6g r=%.6g worst_err=%.6e\n', ...
        k, nx, nt, dxe(k), dte(k), r, errs(k));
end
assert(errs(1) > errs(2) && errs(2) > errs(3), '加密网格后误差不减反增，求解或解析解有错');
slope_mem = (log(errs(1) / errs(2)) / log(2.0) + log(errs(2) / errs(3)) / log(2.0)) / 2.0;
fprintf('SWEEPSLOPE in_memory=%.6f\n', slope_mem);

RF = table((1:3)', NXS, nts, dxe, dte, errs, ...
    'VariableNames', {'k', 'nx', 'nt', 'dx', 'dt', 'worst_err'});

db = sqlite(':memory:', 'create');
[o1, i1] = execute(db, ['CREATE TABLE sweep(run_id INTEGER, a REAL, t_end REAL, ' ...
    'nx INTEGER, nt INTEGER, r REAL, worst_err REAL, ctr_avg REAL)']);
assert(o1 == 1, '建 sweep 表失败');
w1 = sqlwrite(db, 'sweep', SW);
assert(w1 == n_runs, 'sqlwrite 报告行数与扫描点数不符');
[o2, i2] = execute(db, ['CREATE TABLE refine(k INTEGER, nx INTEGER, nt INTEGER, ' ...
    'dx REAL, dt REAL, worst_err REAL)']);
assert(o2 == 1, '建 refine 表失败');
w2 = sqlwrite(db, 'refine', RF);
assert(w2 == 3, 'refine 表行数不符');

execute(db, 'BEGIN');
execute(db, 'SAVEPOINT inner_pt');
execute(db, 'INSERT INTO sweep VALUES (999, 99.0, 0.02, 41, 201, 1.5, 1.0, 0.0)');
CBAD = fetch(db, 'SELECT COUNT(*) AS c FROM sweep');
assert(CBAD.c == n_runs + 1, '坏行没被插进去，那这条撤销演示就是空的');
execute(db, 'ROLLBACK TO inner_pt');
CA1 = fetch(db, 'SELECT COUNT(*) AS c FROM sweep');
fprintf('SWEEPTXN after_inner_insert=%d after_rollback_to=%d want=%d\n', ...
    CBAD.c, CA1.c, n_runs);
assert(CA1.c == n_runs, '内层撤销没把坏行撤掉');
commit(db);
CA2 = fetch(db, 'SELECT COUNT(*) AS c FROM sweep');
assert(CA2.c == n_runs, '外层提交后行数变了');

G = fetch(db, ['SELECT a, COUNT(*) AS n, AVG(worst_err) AS e_avg, ' ...
    'MIN(worst_err) AS e_min, MAX(worst_err) AS e_max FROM sweep GROUP BY a ORDER BY a ASC']);
fprintf('SWEEPGROUP rows=%d\n', size(G.a, 1));
assert(size(G.a, 1) == numel(AV), 'GROUP BY 的组数与扫描档位不符');
worst_gap = 0.0;
for gi = 1:numel(AV)
    sel = (A == AV(gi));
    n_mem = sum(sel);
    e_mem = WERR(sel);
    g_n = G.n(gi); g_avg = G.e_avg(gi); g_min = G.e_min(gi); g_max = G.e_max(gi);
    d1 = abs(g_n - n_mem);
    d2 = abs(g_avg - mean(e_mem));
    d3 = abs(g_min - min(e_mem));
    d4 = abs(g_max - max(e_mem));
    worst_gap = max([worst_gap d1 d2 d3 d4]);
    fprintf('SWEEPGAP gi=%d a=%.4g n=%d/%d d_avg=%.3e d_min=%.3e d_max=%.3e\n', ...
        gi, AV(gi), g_n, n_mem, d2, d3, d4);
end
assert(worst_gap < 1e-12, 'SQL 的 GROUP BY 聚合与内存另算的那份不一致');

BEST = fetch(db, 'SELECT run_id, a, worst_err FROM sweep ORDER BY worst_err ASC LIMIT 1');
[bi, bj] = min(WERR);
assert(BEST.run_id == bj, 'SQL 的 argmin 与内存 argmin 不是同一个运行');
fprintf('SWEEPBEST sql_id=%d mem_id=%d a=%.4g err=%.6e\n', BEST.run_id, bj, BEST.a, BEST.worst_err);

STAB = fetch(db, 'SELECT MAX(r) AS r_max, COUNT(*) AS n_unstable FROM sweep WHERE r > 0.5');
fprintf('SWEEPSTAB r_max=%.6g n_unstable=%d\n', STAB.r_max, STAB.n_unstable);
assert(STAB.n_unstable == 0, '扫描表里混进了稳定域外的点');

E2 = fetch(db, 'SELECT worst_err FROM refine ORDER BY k ASC');
assert(size(E2.worst_err, 1) == 3, '从库里取回的加密档数不符');
slope_sql = (log(E2.worst_err(1) / E2.worst_err(2)) / log(2.0) + ...
    log(E2.worst_err(2) / E2.worst_err(3)) / log(2.0)) / 2.0;
d_slope = abs(slope_sql - slope_mem);
fprintf('SWEEPSLOPE sql=%.6f mem=%.6f absdiff=%.3e\n', slope_sql, slope_mem, d_slope);
assert(d_slope < 1e-12, 'SQL 取回的误差算出的收敛斜率与内存那份不一致');
assert(slope_sql > 1.5 && slope_sql < 2.6, '收敛斜率不在二阶格式应有的范围里');

opts = databaseImportOptions(db, 'sweep');
assert(isstruct(opts), 'databaseImportOptions 没返回 struct');
opts.SelectedVariableNames = {'a', 'worst_err'};
OP = sqlread(db, 'sweep', 'Options', opts);
assert(size(OP, 2) == 2, 'SelectedVariableNames 没让 sqlread 只取那两列');
assert(size(OP.a, 1) == n_runs, '选项路径取回的行数不符');
d_opt = abs(sum(OP.worst_err) - sum(WERR));
fprintf('SWEEPOPT cols=%d rows=%d d_sum=%.3e\n', size(OP, 2), size(OP.a, 1), d_opt);
assert(d_opt < 1e-12, '选项路径取回的列和与内存不符');

BACK = sqlread(db, 'sweep');
d_w = max(abs(BACK.worst_err - WERR));
d_c = max(abs(BACK.ctr_avg - MCTR));
fprintf('SWEEPROUND max_abs_diff_err=%.3e max_abs_diff_ctr=%.3e\n', d_w, d_c);
assert(d_w < 1e-12 && d_c < 1e-12, '经库往返后扫描结果被改写了');

close(db);
fprintf('SWEEP_OK runs=%d groups=%d refine=%d slope=%.6f tx=%d d_round=%.3e\n', ...
    n_runs, numel(AV), 3, slope_sql, CA2.c, d_w);
