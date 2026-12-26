#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include "../src/lines.h"

int main(void)
{
    const wchar_t* sample =
        L"<c=#808080>[23:41]</c><c=#CCCCCC>[G]</c> <c=#FFBC3C>[\u540d\u626c\u5929\u4e0b]</c> "
        L"<a=0><quote=8>\u624b\u827a\u5927\u5e08\u53ec\u5524\u5927\u4eba</a><quote=9>\uff1a"
        L"\u961f\u53cb\u7684\u7279\u6548\u7279\u522b\u591a";
    const wchar_t* expect =
        L"[23:41][G] [\u540d\u626c\u5929\u4e0b] \u624b\u827a\u5927\u5e08\u53ec\u5524\u5927\u4eba\uff1a"
        L"\u961f\u53cb\u7684\u7279\u6548\u7279\u522b\u591a";
    const wchar_t* body_expect = L"\u961f\u53cb\u7684\u7279\u6548\u7279\u522b\u591a";
    const wchar_t* midnight =
        L"<c=#808080>[0:08]</c><c=#CCCCCC>[\u516c\u4f1a6]</c> "
        L"<c=#9E8E5A>[\u6c38\u5b89\u5c45]</c> "
        L"<c=#9E8E5A><quote=4>\u4f60\u7684\u963f\u591a</c><quote=5>\uff1a\u4e94\u6b21\u6821\u9a8c";
    const wchar_t* midnight_plain =
        L"[0:08][\u516c\u4f1a6] [\u6c38\u5b89\u5c45] \u4f60\u7684\u963f\u591a\uff1a\u4e94\u6b21\u6821\u9a8c";
    const wchar_t* midnight_body = L"\u4e94\u6b21\u6821\u9a8c";
    const wchar_t* partial =
        L"<c=#808080>[23:41]</c> <quote>[&ABCDEF]\uff1a\u4e2d\u95f4\u6001";
    const wchar_t* system_line = L"<c=#808080>[23:42]</c> \u6ca1\u4eba\u80fd\u542c\u89c1\u4f60\u3002";
    wchar_t out[CCH_LINE_MAX];
    uint64_t seq = 0;
    CchLine* ln = (CchLine*)malloc(sizeof(CchLine));
    int ok = 1;

    if (!ln) return 2;
    cch_lines_reset();
    cch_markup_to_plain(sample, (uint32_t)wcslen(sample), out, CCH_LINE_MAX);
    if (wcscmp(out, expect) != 0) {
        wprintf(L"markup mismatch: [%ls]\n", out);
        ok = 0;
    }
    if (!cch_lines_consider(sample, (uint32_t)wcslen(sample), 1000, &seq) || seq == 0) {
        printf("consider final line failed\n"); ok = 0;
    }
    if (!cch_lines_get(seq, ln) || wcscmp(ln->text, expect) != 0 ||
        wcscmp(ln->content, body_expect) != 0) {
        printf("stored line/body mismatch\n"); ok = 0;
    }
    if (cch_lines_consider(sample, (uint32_t)wcslen(sample), 1000, &seq)) {
        printf("duplicate was not suppressed\n"); ok = 0;
    }
    /* Even much later, a re-decoded identical backlog line must collapse. */
    if (cch_lines_consider(sample, (uint32_t)wcslen(sample), 9000, &seq)) {
        printf("late duplicate was not suppressed\n"); ok = 0;
    }
    if (cch_lines_consider(partial, (uint32_t)wcslen(partial), 1001, &seq)) {
        printf("partial pass was not rejected\n"); ok = 0;
    }
    if (!cch_lines_consider(system_line, (uint32_t)wcslen(system_line), 1002, &seq)) {
        printf("system line rejected\n"); ok = 0;
    }
    if (!cch_lines_consider(midnight, (uint32_t)wcslen(midnight), 1003, &seq)) {
        printf("single-digit hour line rejected\n"); ok = 0;
    } else if (!cch_lines_get(seq, ln) || wcscmp(ln->text, midnight_plain) != 0 ||
               wcscmp(ln->content, midnight_body) != 0) {
        printf("midnight line/body mismatch: [%ls] [%ls]\n", ln->text, ln->content);
        ok = 0;
    }
    if (cch_lines_count() != 3) {
        printf("count=%u expected 3\n", cch_lines_count()); ok = 0;
    }
    free(ln);
    printf("LINES TEST: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
