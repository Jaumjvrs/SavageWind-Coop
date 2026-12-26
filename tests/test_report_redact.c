// tests/test_report_redact.c: the Problem report's private-text helpers (runtime/report_redact.h).
// clang -std=gnu11 -I runtime tests/test_report_redact.c -o test_report_redact.exe && ./test_report_redact.exe
#include <stdio.h>
#include <string.h>

#include "report_redact.h"

static int fails;
static void check(const char *what, const char *in, const char *word, const char *want) {
    char buf[512];
    snprintf(buf, sizeof buf, "%s", in);
    size_t n = strlen(buf);
    if (word) redact_text((unsigned char *)buf, n, word);
    else redact_user_dirs((unsigned char *)buf, n);
    if (strcmp(buf, want)) printf("FAIL %s:\n  got  %s\n  want %s\n", what, buf, want), fails++;
}

int main(void) {
    check("windows path", "[paths] data: C:\\Users\\Joao Silva\\AppData\\x", NULL, "[paths] data: C:\\Users\\**********\\AppData\\x");
    check("forward slashes", "C:/Users/ana/Downloads/a.zip", NULL, "C:/Users/***/Downloads/a.zip");
    check("linux home", "/home/bob/.local/share", NULL, "/home/***/.local/share");
    check("path end", "dir C:\\Users\\zed", NULL, "dir C:\\Users\\***");
    check("quoted name", "our name: \"Jo\"", "Jo", "our name: \"**\"");
    check("short bare name kept", "Jo walks", "Jo", "Jo walks");
    check("bare name", "profile Gabriela.icc found", "Gabriela", "profile ********.icc found");
    check("name inside a word kept", "WaitGabriela2", "Gabriela", "WaitGabriela2");
    check("every copy", "\"Kai\" and \"Kai\"", "Kai", "\"***\" and \"***\"");
    check("empty word", "abc", "", "abc");
    if (!fails) printf("PASS report redaction: user folders, quoted and whole-word names\n");
    return fails != 0;
}
