/* CRASH_PROBE —— 常驻可复现的「内核 NULL 串崩溃」复现器（一次性进程，逐臂判决）。 */
#include <stdio.h>
#include <math.h>
#include "bex/bex.h"

static void bbegin(const char *t) { printf("BCP_BEGIN_%s\n", t); fflush(stdout); }

BALTAM_PLUGIN_FCN(f_ok)
{
    bbegin("ok");
    plhs[0] = bxCreateStringScalar("ok-arm");
}

BALTAM_PLUGIN_FCN(f_err)
{
    bbegin("err");
    bxErrMsgTxt("crash_probe: deliberate catchable error (ERR-arm check).");
}

BALTAM_PLUGIN_FCN(f_safe)
{
    bxArray *a;
    bbegin("safe");
    a = bxCreateStringMatrix(3, 1);
    if (!a) { plhs[0] = bxCreateDoubleScalar(0.0); return; }
    bxSetString(a, 0, "abc");
    bxSetString(a, 1, "");
    bxSetString(a, 2, "xyz");
    plhs[0] = a;
}

BALTAM_PLUGIN_FCN(f_null_scalar)
{
    bbegin("null_scalar");
    plhs[0] = bxCreateStringScalar(NULL);
}

BALTAM_PLUGIN_FCN(f_null_set)
{
    bxArray *a;
    bbegin("null_set");
    a = bxCreateStringMatrix(2, 1);
    if (!a) { plhs[0] = bxCreateDoubleScalar(0.0); return; }
    bxSetString(a, 0, "before-null");
    bxSetString(a, 1, NULL);
    plhs[0] = a;
}

static char const *const hlp = "\ncrash_probe step.\n";

BALTAM_PLUGIN_FCN(f_acc)
{
    const bxArray *a, *w;
    const double *dd, *wd;
    const float   *ss;
    const int64_t *i64;
    const int32_t *i32;
    const int16_t *i16;
    const int8_t  *i8;
    const bool    *lg;
    double want, alt, got;
    int has_typed;

    (void)nlhs;
    if (nrhs < 2) { bxErrMsgTxt("crash_probe: cp_acc needs (array, expected)."); return; }
    a = prhs[0];
    wd = bxGetDoublesRO(prhs[1]);
    want = wd ? wd[0] : 0.0;
    bbegin("acc");
    printf("BCP_PRED n=%d isLogical=%d isInt8=%d isInt16=%d isInt32=%d isInt64=%d isSingle=%d isDouble=%d isNumeric=%d\n",
           (int)bxGetNumberOfElements(a), bxIsLogical(a), bxIsInt8(a), bxIsInt16(a),
           bxIsInt32(a), bxIsInt64(a), bxIsSingle(a), bxIsDouble(a), bxIsNumeric(a));
    dd = bxGetDoublesRO(a);
    printf("BCP_ACC doublesRO_null=%d\n", dd == NULL);
    if (dd) {
        got = dd[0];
        printf("BCP_ACC doublesRO_first=%.17g want=%.17g\n", got, want);
        printf("BCP_ACC_VERDICT %s\n", (fabs(got - want) < 1e-9) ? "alias_ok" : "misaligned");
    } else {
        printf("BCP_ACC_VERDICT null\n");
    }
    has_typed = 0; alt = 0.0;
    ss = bxGetSinglesRO(a);  if (ss) { has_typed = 1; alt = (double)ss[0]; }
    i64 = bxGetInt64sRO(a);  if (i64) { has_typed = 1; alt = (double)i64[0]; }
    i32 = bxGetInt32sRO(a);  if (i32) { has_typed = 1; alt = (double)i32[0]; }
    i16 = bxGetInt16sRO(a);  if (i16) { has_typed = 1; alt = (double)i16[0]; }
    i8 = bxGetInt8sRO(a);    if (i8) { has_typed = 1; alt = (double)i8[0]; }
    lg = bxGetLogicalsRO(a); if (lg) { has_typed = 1; alt = (double)(*lg != 0); }
    printf("BCP_ACC typed_first=%.17g has_typed=%d typed_matches=%d\n",
           alt, has_typed, has_typed && fabs(alt - want) < 1e-9);
    fflush(stdout);
    plhs[0] = bxCreateDoubleScalar(0.0);
    printf("BCP_DONE_acc\n"); fflush(stdout);
}

static bexfun_info_t flist[] = {
    { "cp_ok", f_ok, hlp },
    { "cp_err", f_err, hlp },
    { "cp_safe", f_safe, hlp },
    { "cp_null_scalar", f_null_scalar, hlp },
    { "cp_null_set", f_null_set, hlp },
    { "cp_acc", f_acc, hlp },
    { "", NULL, NULL },
};

bexfun_info_t *bxPluginFunctions(void) { return flist; }

int bxPluginInit(int nrhs, const bxArray *prhs[])
{
    (void)nrhs; (void)prhs;
    printf("BCP_INIT_bxcrash_probe\n"); fflush(stdout);
    return 0;
}

int bxPluginFini(void) { return 0; }
