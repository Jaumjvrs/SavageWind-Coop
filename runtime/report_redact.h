// (co-op) Problem report helpers (runtime/problem_report.c; tested by tests/test_report_redact.c): hide private
// text in a log before it goes into the zip.
#pragma once

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

// (co-op, 2026-11-28) Logs from these players end up in public GitHub issues: also hidden are the Windows account's
// folder name in paths (C:\Users\<name>\...), the account name, the co-op names (ours and the other players'), the
// host name typed to join and the room code. Each is overwritten with '*' (same size). A quoted name is always
// hidden; a bare one when it is 4+ characters and a whole word (a short name could be a common word in the log).
static inline bool word_char(unsigned char ch) { return isalnum(ch) || ch == '_' || ch >= 0x80; }
static inline void redact_text(unsigned char *data, size_t size, const char *word) {
    size_t n = word ? strlen(word) : 0;
    if (!n || n > size) return;
    for (size_t i = 0; i + n <= size; i++) {
        if (memcmp(data + i, word, n)) continue;
        bool quoted = i > 0 && data[i - 1] == '"' && i + n < size && data[i + n] == '"';
        bool whole = (i == 0 || !word_char(data[i - 1])) && (i + n == size || !word_char(data[i + n]));
        if (quoted || (n >= 4 && whole)) memset(data + i, '*', n), i += n - 1;
    }
}
static inline void redact_user_dirs(unsigned char *data, size_t size) {
    static const char *const marks[] = {"\\Users\\", "/Users/", "\\users\\", "/users/", "/home/"};
    for (size_t m = 0; m < sizeof marks / sizeof marks[0]; m++) {
        size_t k = strlen(marks[m]);
        for (size_t i = 0; i + k < size; i++) {
            if (memcmp(data + i, marks[m], k)) continue;
            size_t j = i + k;
            while (j < size && data[j] != '\\' && data[j] != '/' && data[j] != '"' && data[j] != '\n' && data[j] != '\r')
                data[j++] = '*';
            i = j;
        }
    }
}
