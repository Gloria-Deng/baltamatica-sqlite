
% PERF_COMPARE_CASE  三档性能对照：SQLite 插件 vs CSV 中转，同一份 10 万行数据
%   判决： 最后一行 PERF_CASE_OK；任何一段缺读数 / 行数不符 / 两臂算的不是同一个值
%          → PERF_CASE_FAILED 并非零退出。
Q = char(39);
N = 100000;
THR = 320.0;

fprintf('PERFN rows=%d thr=%.4f\n', N, THR);

t0 = tic;
tt = (0:N-1)' * 0.001;
xx = mod((0:N-1)', 101) * 0.01;
TT = 300.0 + 25.0 * exp(-tt) .* sin(xx * pi);
qq = 12.5 + 0.5 * cos(tt * 3.0);
M = [tt xx TT qq];
DATA = table(tt, xx, TT, qq, 'VariableNames', ...
    {['t_sec'], ['x_pos'], ['T_val'], ['q_flux']});
gt_sum = sum(TT); gt_max = max(TT); gt_min = min(TT);
n_sel = sum(TT > THR);
fprintf('PERFGEN ms=%.1f rows=%d c3sum=%.6f c3max=%.6f c3min=%.6f selrows=%d\n', ...
    toc(t0)*1000, size(M,1), gt_sum, gt_max, gt_min, n_sel);
assert(size(M,1) == N, '生成行数与 N 不符');
assert(n_sel > 0, '筛选阈值为 0 行：分母为零的对照没有意义');

DBF = 'perf_case.db';
load_plugin('sqlite');
fprintf('PERFA_VERSION %s\n', sqliteversion());

t0 = tic;
db = sqlite(DBF, 'create');
[okDrop, ~] = execute(db, 'DROP TABLE IF EXISTS 观测');
assert(okDrop == 1, 'DROP IF EXISTS 未执行');
[okDDL, infoDDL] = execute(db, ['CREATE TABLE 观测(' ...
    't_sec REAL, x_pos REAL, T_val REAL, q_flux REAL)']);
assert(okDDL == 1, '建表失败');
tA_write = toc(t0);
fprintf('PERF arm=A seg=open ms=%.1f ddl=%s drop=%s\n', tA_write*1000, num2str(okDDL), num2str(okDrop));

t0 = tic;
W = sqlwrite(db, '观测', DATA);
tA_wr = toc(t0);
fprintf('PERF arm=A seg=write ms=%.1f rows=%d\n', tA_wr*1000, W);
assert(W == N, 'sqlwrite 报告行数与表行数不符');

t0 = tic;
AGG = fetch(db, ['SELECT COUNT(*) AS n, AVG(T_val) AS a, MAX(T_val) AS mx, MIN(T_val) AS mn FROM 观测']);
tA_agg = toc(t0);
fprintf('PERF arm=A seg=aggregate ms=%.1f rows=%d n=%s avg=%.6f max=%.6f min=%.6f\n', ...
    tA_agg*1000, size(AGG.n,1), num2str(AGG.n), AGG.a, AGG.mx, AGG.mn);
assert(AGG.n == N, 'SQL 聚合的行数与落库行数不符');

t0 = tic;
SEL = fetch(db, ['SELECT t_sec, T_val FROM 观测 WHERE T_val > ' num2str(THR)]);
tA_ft = toc(t0);
nA_sel = size(SEL.t_sec, 1);
fprintf('PERF arm=A seg=fetch ms=%.1f rows=%d\n', tA_ft*1000, nA_sel);

t0 = tic;
BACK = sqlread(db, '观测');
tA_read = toc(t0);
fprintf('PERF arm=A seg=readback ms=%.1f rows=%d\n', tA_read*1000, size(BACK.T_val,1));
close(db);

CSVF = 'perf_case.csv';

t0 = tic;
writematrix(M, CSVF);
tB_wr = toc(t0);
fprintf('PERF arm=B seg=write ms=%.1f rows=%d\n', tB_wr*1000, size(M,1));

t0 = tic;
RM = readmatrix(CSVF);
agg_sum = sum(RM(:,3)); agg_max = max(RM(:,3)); agg_min = min(RM(:,3));
tB_agg = toc(t0);
fprintf('PERF arm=B seg=aggregate ms=%.1f rows=%d n=%s avg=%.6f max=%.6f min=%.6f\n', ...
    tB_agg*1000, size(RM,1), num2str(size(RM,1)), agg_sum/size(RM,1), agg_max, agg_min);
assert(size(RM,1) == N, 'CSV 读回行数与写入行数不符（实测 csvread 会静默丢首行）');

t0 = tic;
RS = readmatrix(CSVF);
SELb = RS(RS(:,3) > THR, :);
tB_ft = toc(t0);
nB_sel = size(SELb, 1);
fprintf('PERF arm=B seg=fetch ms=%.1f rows=%d\n', tB_ft*1000, nB_sel);

t0 = tic;
RB = readmatrix(CSVF);
tB_read = toc(t0);
fprintf('PERF arm=B seg=readback ms=%.1f rows=%d\n', tB_read*1000, size(RB,1));

tol_A = 1e-9 * max(1.0, abs(gt_sum));
dA_sum = abs(AGG.a * N - gt_sum);
dB_sum = abs(agg_sum - gt_sum);
dA_max = abs(AGG.mx - gt_max);
dB_max = abs(agg_max - gt_max);
dA_min = abs(AGG.mn - gt_min);
dB_min = abs(agg_min - gt_min);
fprintf('PERFAGREE gt_sum=%.6f gt_max=%.6f gt_min=%.6f\n', gt_sum, gt_max, gt_min);
fprintf('PERFLOSS arm=A lossless=%s d_sum=%.3e d_max=%.3e d_min=%.3e\n', ...
    num2str(dA_sum < tol_A && dA_max < 1e-9 && dA_min < 1e-9), dA_sum, dA_max, dA_min);
fprintf('PERFLOSS arm=B lossless=%s d_sum=%.3e d_max=%.3e d_min=%.3e\n', ...
    num2str(dB_sum < tol_A && dB_max < 1e-9 && dB_min < 1e-9), dB_sum, dB_max, dB_min);
assert(dA_sum < tol_A, '插件臂的 AVG(T)*N 与内存真值不符（本臂按无损要求）');
assert(dA_max < 1e-9 && dA_min < 1e-9, '插件臂的 MAX/MIN 与真值不符（本臂按无损要求）');
assert(dB_sum < 1.0 && dB_max < 1e-3 && dB_min < 1e-3, ...
       'CSV 臂的误差超出披露上界：中转的有损程度变了，正文那张表要重算');
fprintf('PERFSEL gt=%d A=%d B=%d\n', n_sel, nA_sel, nB_sel);
assert(nA_sel == n_sel, '插件臂取回行数与内存真值不符');
assert(nB_sel == n_sel, 'CSV 臂取回行数与内存真值不符');

fprintf('PERFTOT arm=A write=%.1f aggregate=%.1f fetch=%.1f readback=%.1f total=%.1f\n', ...
    tA_wr*1000, tA_agg*1000, tA_ft*1000, tA_read*1000, ...
    (tA_wr + tA_agg + tA_ft + tA_read)*1000);
fprintf('PERFTOT arm=B write=%.1f aggregate=%.1f fetch=%.1f readback=%.1f total=%.1f\n', ...
    tB_wr*1000, tB_agg*1000, tB_ft*1000, tB_read*1000, ...
    (tB_wr + tB_agg + tB_ft + tB_read)*1000);

fprintf('PERF_CASE_OK arms=2 segments=4 rows=%d selrows=%d\n', N, n_sel);
