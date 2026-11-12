
% NATIVE_BASELINE_CASE  第三臂：北太天元**原生二进制持久化**（save/load .mat）做同样的四段。
%   判决： 最后一行 NATIVE_CASE_OK；任何一段缺读数 -> 驱动侧 NATIVE/SWEEP 判据红并非零退出。
N = 100000;
THR = 320.0;

tt = (0:N-1)' * 0.001;
xx = mod((0:N-1)', 101) * 0.01;
TT = 300.0 + 25.0 * exp(-tt) .* sin(xx * pi);
qq = 12.5 + 0.5 * cos(tt * 3.0);
M = [tt xx TT qq];
gt_sum = sum(TT); gt_max = max(TT);
gt_sel = sum(TT > THR);
fprintf('PERFN rows=%d thr=%.4f c3sum=%.6f c3max=%.6f selrows=%d\n', ...
    N, THR, gt_sum, gt_max, gt_sel);

t0 = tic;
save('nat_base.mat', 'M');
w_ms = toc(t0) * 1000.0;
fprintf('PERF arm=C seg=write ms=%.1f rows=%d cols=4\n', w_ms, N);

t1 = tic;
S1 = load('nat_base.mat');
a_ms = toc(t1) * 1000.0;
c3 = S1.M(:, 3);
fprintf('PERF arm=C seg=aggregate ms=%.1f rows=%d sum=%.6f max=%.6f min=%.6f\n', ...
    a_ms, size(S1.M, 1), sum(c3), max(c3), min(c3));

t2 = tic;
S2 = load('nat_base.mat');
idx = S2.M(:, 3) > THR;
F = S2.M(idx, :);
f_ms = toc(t2) * 1000.0;
fprintf('PERF arm=C seg=fetch ms=%.1f rows=%d\n', f_ms, size(F, 1));
fprintf('PERFSEL gt=%d C=%d\n', gt_sel, size(F, 1));

t3 = tic;
S3 = load('nat_base.mat');
rb_ms = toc(t3) * 1000.0;
fprintf('PERF arm=C seg=readback ms=%.1f rows=%d\n', rb_ms, size(S3.M, 1));

d_sum = abs(sum(S3.M(:, 3)) - gt_sum);
d_max = abs(max(S3.M(:, 3)) - gt_max);
d_cell = max(abs(S3.M(:, 3) - TT));
lossless = 0;
if d_cell == 0.0
    lossless = 1;
end
fprintf('PERFLOSS arm=C lossless=%d d_sum=%.6e d_max=%.6e d_cell=%.6e\n', ...
    lossless, d_sum, d_max, d_cell);
fprintf('PERFTOT arm=C write=%.1f aggregate=%.1f fetch=%.1f readback=%.1f total=%.1f\n', ...
    w_ms, a_ms, f_ms, rb_ms, w_ms + a_ms + f_ms + rb_ms);

fprintf('NATIVE_CASE_OK segs=4 rows=%d lossless=%d total_ms=%.1f\n', ...
    N, lossless, w_ms + a_ms + f_ms + rb_ms);
