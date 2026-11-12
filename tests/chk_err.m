%CHK_ERR 断言「调用必须报错」，并核对报错原因子串。
%   只判「有没有红」是不够的：必须核对为什么红。
function chk_err(name, f, sub)
try
    f();
    chk(name, false, '未按预期报错（正常返回了）');
catch e
    if nargin < 3 || isempty(sub)
        chk(name, true, emsg(e));
    else
        chk(name, ~isempty(strfind(emsg(e), sub)), ...
            sprintf('消息需含「%s」；实际：%s', sub, emsg(e)));
    end
end
end
