%CHK 测试断言器。计数与汇总必须同在 chk 内：北太天元 persistent 变量不跨函数共享，
%    另开汇总函数读到的永远是空值（曾致「跑完无总计」），故汇总只走 chk('summary')。
function ok = chk(name, cond, info)

persistent npass nfail tot failures
if isempty(npass), npass = 0; nfail = 0; tot = 0; failures = {}; end

if strcmpi(name, 'summary')
    fprintf('----\n');
    if nfail > 0
        fprintf('失败明细（%d 条）：\n', numel(failures));
        for i = 1:numel(failures)
            fprintf('  - %s\n', failures{i});
        end
    end
    fprintf('总计 %d 条断言：通过 %d，失败 %d\n', tot, npass, nfail);
    if tot > 0 && nfail == 0
        fprintf('PLUGIN_TESTS_ALL_PASS\n');
    else
        fprintf('PLUGIN_TESTS_FAILED\n');
    end
    ok = (nfail == 0);
    if nargout == 0, clear ok; end
    return
end

if strcmpi(name, 'reset')
    npass = 0; nfail = 0; tot = 0; failures = {};
    ok = true;
    if nargout == 0, clear ok; end
    return
end

tot = tot + 1;
if nargin < 3, info = ''; end
if logical(cond)
    npass = npass + 1;
    fprintf('PASS  | %-46s | %s\n', name, info);
    ok = true;
else
    nfail = nfail + 1;
    failures{end+1} = sprintf('%s :: %s', name, info);
    fprintf('FAIL  | %-46s | %s\n', name, info);
    ok = false;
end
if nargout == 0, clear ok; end
end
