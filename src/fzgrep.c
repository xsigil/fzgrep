/*
 * fzgrep - A lightweight OpenMP-parallelized fuzzy line matcher
 * Copyright (C) 2026 Masahiro Sugaya <xsigil@section-9.sh>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#define _POSIX_C_SOURCE 200809L
#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <omp.h>

#define MAX_LINE_LENGTH 2048
#define CHUNK_SIZE 8192
#define MAX_DELIMS 64
#define MAX_PATTERNS 64

typedef struct {
    char text[MAX_LINE_LENGTH];
    size_t line_no;
} LineItem;

/*
 * Holds a matched line along with its surrounding context lines (-B, -A, -C).
 * Storing context as LineItem arrays keeps line numbers intact for both
 * plain-text grep-style output and JSONL output.
 */
typedef struct {
    char line[MAX_LINE_LENGTH];
    double similarity;
    size_t line_no;
    size_t col_no;
    size_t word_no;
    const char *query;

    LineItem *before;
    int before_count;

    LineItem *after;
    int after_count;
} MatchResult;

typedef struct {
    double similarity;
    size_t col_no;
    size_t word_no;
} WordMatchInfo;

/*
 * Byte-level Levenshtein distance computation using dynamic single-row caching.
 * Time complexity: O(N*M), Space complexity: O(N)
 */
size_t levenshtein_n(const char *a, const size_t length, const char *b, const size_t bLength) {
    if (a == b) return 0;
    if (length == 0) return bLength;
    if (bLength == 0) return length;

    size_t *cache = calloc(length, sizeof(size_t));
    if (!cache) return SIZE_MAX;

    size_t index = 0, bIndex = 0, distance, bDistance, result;
    char code;

    while (index < length) {
        cache[index] = index + 1;
        index++;
    }

    while (bIndex < bLength) {
        code = b[bIndex];
        result = distance = bIndex++;
        index = SIZE_MAX;

        while (++index < length) {
            bDistance = code == a[index] ? distance : distance + 1;
            distance = cache[index];
            cache[index] = result = distance > result
                ? (bDistance > result ? result + 1 : bDistance)
                : (bDistance > distance ? distance + 1 : bDistance);
        }
    }

    free(cache);
    return result;
}

/*
 * Decodes a single UTF-8 code point starting at s (reading at most max_len bytes).
 * Returns the number of bytes consumed (1..4) and writes the code point to *cp_out.
 * Invalid or truncated UTF-8 bytes fall back to (0x10000000u | byte) and consume 1 byte,
 * preventing infinite loops or crashes on corrupted Web streams.
 */
static size_t utf8_next(const unsigned char *s, size_t max_len, uint32_t *cp_out) {
    if (max_len == 0) {
        *cp_out = 0;
        return 0;
    }

    unsigned char c0 = s[0];
    if (c0 < 0x80) {
        *cp_out = c0;
        return 1;
    }

    if ((c0 & 0xE0) == 0xC0 && max_len >= 2 &&
        (s[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c0 & 0x1F) << 6) |
                      (uint32_t)(s[1] & 0x3F);
        if (cp >= 0x80) {
            *cp_out = cp;
            return 2;
        }
    } else if ((c0 & 0xF0) == 0xE0 && max_len >= 3 &&
               (s[1] & 0xC0) == 0x80 &&
               (s[2] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c0 & 0x0F) << 12) |
                      ((uint32_t)(s[1] & 0x3F) << 6) |
                      (uint32_t)(s[2] & 0x3F);
        if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
            *cp_out = cp;
            return 3;
        }
    } else if ((c0 & 0xF8) == 0xF0 && max_len >= 4 &&
               (s[1] & 0xC0) == 0x80 &&
               (s[2] & 0xC0) == 0x80 &&
               (s[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(c0 & 0x07) << 18) |
                      ((uint32_t)(s[1] & 0x3F) << 12) |
                      ((uint32_t)(s[2] & 0x3F) << 6) |
                      (uint32_t)(s[3] & 0x3F);
        if (cp >= 0x10000 && cp <= 0x10FFFF) {
            *cp_out = cp;
            return 4;
        }
    }

    *cp_out = 0x10000000u | (uint32_t)c0;
    return 1;
}

/*
 * Decodes a NUL-terminated UTF-8 string into an array of Unicode code points.
 */
static size_t utf8_decode(const char *src, uint32_t *out, size_t max_out) {
    size_t byte_len = strlen(src);
    size_t pos = 0;
    size_t n = 0;

    while (pos < byte_len && n < max_out) {
        uint32_t cp;
        size_t step = utf8_next((const unsigned char *)&src[pos], byte_len - pos, &cp);
        out[n++] = cp;
        pos += step;
    }
    return n;
}

/*
 * Counts the number of UTF-8 characters (code points) in a byte slice of length byte_len.
 */
static size_t utf8_count_chars(const char *s, size_t byte_len) {
    size_t pos = 0;
    size_t chars = 0;

    while (pos < byte_len) {
        uint32_t dummy;
        size_t step = utf8_next((const unsigned char *)&s[pos], byte_len - pos, &dummy);
        pos += step;
        chars++;
    }
    return chars;
}

/*
 * Levenshtein distance computation on Unicode code point arrays.
 * Time complexity: O(N*M), Space complexity: O(N)
 */
static size_t levenshtein_u32(const uint32_t *a, size_t length, const uint32_t *b, size_t bLength) {
    if (a == b) return 0;
    if (length == 0) return bLength;
    if (bLength == 0) return length;

    size_t *cache = calloc(length, sizeof(size_t));
    if (!cache) return SIZE_MAX;

    size_t index = 0, bIndex = 0, distance, bDistance, result;
    uint32_t code;

    while (index < length) {
        cache[index] = index + 1;
        index++;
    }

    while (bIndex < bLength) {
        code = b[bIndex];
        result = distance = bIndex++;
        index = SIZE_MAX;

        while (++index < length) {
            bDistance = (code == a[index]) ? distance : distance + 1;
            distance = cache[index];
            cache[index] = result = distance > result
                ? (bDistance > result ? result + 1 : bDistance)
                : (bDistance > distance ? distance + 1 : bDistance);
        }
    }

    free(cache);
    return result;
}

double levenshtein_similarity_utf8(const char *str1, const char *str2) {
    uint32_t cp1[MAX_LINE_LENGTH];
    uint32_t cp2[MAX_LINE_LENGTH];
    size_t len1 = utf8_decode(str1, cp1, MAX_LINE_LENGTH);
    size_t len2 = utf8_decode(str2, cp2, MAX_LINE_LENGTH);
    if (len1 == 0 && len2 == 0) return 1.0;

    size_t distance = levenshtein_u32(cp1, len1, cp2, len2);
    size_t max_len = len1 > len2 ? len1 : len2;

    return 1.0 - ((double)distance / (double)max_len);
}

double levenshtein_similarity(const char *str1, const char *str2) {
    size_t len1 = strlen(str1);
    size_t len2 = strlen(str2);
    if (len1 == 0 && len2 == 0) return 1.0;

    size_t distance = levenshtein_n(str1, len1, str2, len2);
    size_t max_len = len1 > len2 ? len1 : len2;

    return 1.0 - ((double)distance / (double)max_len);
}

/*
 * Returns the byte length of a delimiter matching at line[i], or 0 if none match.
 */
static size_t match_delim(const char *line, size_t len, size_t i,
                          const char *const *delims, int delim_count) {
    for (int d = 0; d < delim_count; d++) {
        size_t dl = strlen(delims[d]);
        if (dl > 0 && i + dl <= len && memcmp(&line[i], delims[d], dl) == 0) {
            return dl;
        }
    }
    return 0;
}

/*
 * Splits the line into tokens using one or more delimiter strings (or ASCII
 * whitespace if delim_count == 0), finds the maximum similarity, and records
 * the 1-based column position and word/field index.
 *
 * - Default mode (utf8_mode == 0): col_no is 1-based byte offset.
 * - UTF-8 mode   (utf8_mode == 1): col_no is 1-based character (code point) offset,
 *   and token scanning advances strictly on UTF-8 character boundaries.
 */
WordMatchInfo tokenized_similarity(const char *pattern, const char *line,
                                   const char *const *delims, int delim_count,
                                   int utf8_mode) {
    WordMatchInfo best = {0.0, 1, 1};
    size_t word_idx = 0;
    size_t i = 0;
    size_t char_idx = 0;
    size_t len = strlen(line);

    while (i < len) {
        if (delim_count == 0) {
            while (i < len && (line[i] == ' ' || line[i] == '\t')) {
                i++;
                char_idx++;
            }
        } else {
            size_t dl;
            while (i < len && (dl = match_delim(line, len, i, delims, delim_count)) > 0) {
                if (utf8_mode) {
                    char_idx += utf8_count_chars(&line[i], dl);
                }
                i += dl;
            }
        }
        if (i >= len) break;

        size_t start_col = utf8_mode ? (char_idx + 1) : (i + 1);
        word_idx++;

        size_t start = i;
        if (delim_count == 0) {
            while (i < len && line[i] != ' ' && line[i] != '\t') {
                if (utf8_mode) {
                    uint32_t dummy;
                    size_t step = utf8_next((const unsigned char *)&line[i], len - i, &dummy);
                    i += step;
                    char_idx++;
                } else {
                    i++;
                }
            }
        } else {
            while (i < len && match_delim(line, len, i, delims, delim_count) == 0) {
                if (utf8_mode) {
                    uint32_t dummy;
                    size_t step = utf8_next((const unsigned char *)&line[i], len - i, &dummy);
                    i += step;
                    char_idx++;
                } else {
                    i++;
                }
            }
        }
        size_t token_len = i - start;

        char token[MAX_LINE_LENGTH];
        if (token_len >= MAX_LINE_LENGTH) token_len = MAX_LINE_LENGTH - 1;
        memcpy(token, &line[start], token_len);
        token[token_len] = '\0';

        double sim = utf8_mode
            ? levenshtein_similarity_utf8(pattern, token)
            : levenshtein_similarity(pattern, token);
        if (sim > best.similarity) {
            best.similarity = sim;
            best.col_no = start_col;
            best.word_no = word_idx;
            if (best.similarity >= 1.0) break;
        }
    }
    return best;
}

int compare_results(const void *a, const void *b) {
    const MatchResult *ra = (const MatchResult *)a;
    const MatchResult *rb = (const MatchResult *)b;

    if (rb->similarity > ra->similarity) return 1;
    if (rb->similarity < ra->similarity) return -1;

    return strcmp(ra->line, rb->line);
}

/*
 * Frees dynamically allocated context arrays inside a MatchResult array.
 */
static void free_match_results(MatchResult *results, int match_count) {
    for (int i = 0; i < match_count; i++) {
        free(results[i].before);
        free(results[i].after);
    }
    free(results);
}

/*
 * Prints a UTF-8 string properly escaped as a JSON string literal.
 */
static void print_json_string(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
            case '"':  fputs("\\\"", stdout); break;
            case '\\': fputs("\\\\", stdout); break;
            case '\b': fputs("\\b", stdout);  break;
            case '\f': fputs("\\f", stdout);  break;
            case '\n': fputs("\\n", stdout);  break;
            case '\r': fputs("\\r", stdout);  break;
            case '\t': fputs("\\t", stdout);  break;
            default:
                if (*p < 0x20) {
                    printf("\\u%04x", *p);
                } else {
                    putchar(*p);
                }
                break;
        }
    }
    putchar('"');
}

/*
 * Outputs a single MatchResult as one JSONL line.
 */
static void print_match_json(const MatchResult *r, const char *filename,
                             int word_match) {
    fputs("{\"file\":", stdout);
    print_json_string(filename ? filename : "-");
    printf(",\"line\":%zu", r->line_no);
    if (word_match) {
        printf(",\"col\":%zu,\"word\":%zu", r->col_no, r->word_no);
    }
    printf(",\"similarity\":%.4f,\"query\":", r->similarity);
    print_json_string(r->query);
    fputs(",\"text\":", stdout);
    print_json_string(r->line);

    fputs(",\"before\":[", stdout);
    for (int b = 0; b < r->before_count; b++) {
        if (b > 0) putchar(',');
        printf("{\"line\":%zu,\"text\":", r->before[b].line_no);
        print_json_string(r->before[b].text);
        putchar('}');
    }
    fputs("],\"after\":[", stdout);
    for (int a = 0; a < r->after_count; a++) {
        if (a > 0) putchar(',');
        printf("{\"line\":%zu,\"text\":", r->after[a].line_no);
        print_json_string(r->after[a].text);
        putchar('}');
    }
    fputs("]}\n", stdout);
}

void process_chunk(LineItem *items, int count, const char *filename,
                   const char *const *patterns, int pattern_count, double threshold,
                   int show_sim, int show_line_no, int show_filename,
                   int word_match, const char *const *delims, int delim_count,
                   int before_ctx, int after_ctx,
                   int json_output, int utf8_mode, int *printed_any) {
    MatchResult *results = malloc(sizeof(MatchResult) * count);
    if (!results) return;

    int match_count = 0;

    #pragma omp parallel
    {
        MatchResult *local_results = malloc(sizeof(MatchResult) * count);
        int local_count = 0;

        if (local_results) {
            #pragma omp for nowait
            for (int i = 0; i < count; i++) {
                double best_sim = -1.0;
                size_t best_col = 1;
                size_t best_word = 1;
                const char *best_query = patterns[0];

                for (int p = 0; p < pattern_count; p++) {
                    double sim;
                    size_t col_no = 1;
                    size_t word_no = 1;

                    if (word_match) {
                        WordMatchInfo info = tokenized_similarity(patterns[p], items[i].text, delims, delim_count, utf8_mode);
                        sim = info.similarity;
                        col_no = info.col_no;
                        word_no = info.word_no;
                    } else {
                        sim = utf8_mode
                            ? levenshtein_similarity_utf8(patterns[p], items[i].text)
                            : levenshtein_similarity(patterns[p], items[i].text);
                    }

                    if (sim > best_sim) {
                        best_sim = sim;
                        best_col = col_no;
                        best_word = word_no;
                        best_query = patterns[p];
                        if (best_sim >= 1.0) break;
                    }
                }

                if (best_sim >= threshold) {
                    MatchResult *mr = &local_results[local_count];
                    snprintf(mr->line, MAX_LINE_LENGTH, "%s", items[i].text);
                    mr->similarity = best_sim;
                    mr->line_no = items[i].line_no;
                    mr->col_no = best_col;
                    mr->word_no = best_word;
                    mr->query = best_query;

                    // Capture -B (before) context within the current chunk
                    mr->before = NULL;
                    mr->before_count = 0;
                    if (before_ctx > 0 && i > 0) {
                        int start = i - before_ctx;
                        if (start < 0) start = 0;
                        int n = i - start;
                        mr->before = malloc(sizeof(LineItem) * n);
                        if (mr->before) {
                            memcpy(mr->before, &items[start], sizeof(LineItem) * n);
                            mr->before_count = n;
                        }
                    }

                    // Capture -A (after) context within the current chunk
                    mr->after = NULL;
                    mr->after_count = 0;
                    if (after_ctx > 0 && i + 1 < count) {
                        int end = i + 1 + after_ctx;
                        if (end > count) end = count;
                        int n = end - (i + 1);
                        mr->after = malloc(sizeof(LineItem) * n);
                        if (mr->after) {
                            memcpy(mr->after, &items[i + 1], sizeof(LineItem) * n);
                            mr->after_count = n;
                        }
                    }

                    local_count++;
                }
            }

            #pragma omp critical
            {
                for (int i = 0; i < local_count; i++) {
                    results[match_count++] = local_results[i];
                }
            }
            free(local_results);
        }
    }

    qsort(results, match_count, sizeof(MatchResult), compare_results);

    int has_ctx = (before_ctx > 0 || after_ctx > 0);
    const char *disp_file = filename ? filename : "-";

    for (int i = 0; i < match_count; i++) {
        if (json_output) {
            print_match_json(&results[i], filename, word_match);
            *printed_any = 1;
            continue;
        }

        if (has_ctx && *printed_any) {
            printf("--\n");
        }

        // Print -B context lines
        for (int b = 0; b < results[i].before_count; b++) {
            if (show_filename) {
                printf("%s-", disp_file);
            }
            if (show_line_no) {
                printf("%zu-%s\n", results[i].before[b].line_no, results[i].before[b].text);
            } else {
                printf("%s\n", results[i].before[b].text);
            }
        }

        // Print matched line
        if (show_sim) {
            printf("%.2f\t", results[i].similarity);
        }
        if (show_filename) {
            printf("%s:", disp_file);
        }
        if (show_line_no) {
            if (word_match) {
                printf("%zu:%zu:%zu:%s\n", results[i].line_no, results[i].col_no, results[i].word_no, results[i].line);
            } else {
                printf("%zu:%s\n", results[i].line_no, results[i].line);
            }
        } else {
            printf("%s\n", results[i].line);
        }

        // Print -A context lines
        for (int a = 0; a < results[i].after_count; a++) {
            if (show_filename) {
                printf("%s-", disp_file);
            }
            if (show_line_no) {
                printf("%zu-%s\n", results[i].after[a].line_no, results[i].after[a].text);
            } else {
                printf("%s\n", results[i].after[a].text);
            }
        }

        *printed_any = 1;
    }

    free_match_results(results, match_count);
}

int process_file(const char *filename, const char *const *patterns, int pattern_count,
                 double threshold,
                 int show_sim, int show_line_no, int show_filename,
                 int word_match, const char *const *delims, int delim_count,
                 int before_ctx, int after_ctx,
                 int json_output, int utf8_mode, int *printed_any) {
    FILE *fp = filename ? fopen(filename, "r") : stdin;
    if (!fp) {
        fprintf(stderr, "Failed to open '%s': ", filename ? filename : "stdin");
        perror("");
        return 1;
    }

    LineItem *items = malloc(sizeof(LineItem) * CHUNK_SIZE);
    if (!items) {
        fprintf(stderr, "Error: Failed to allocate chunk buffer.\n");
        if (filename) fclose(fp);
        return 1;
    }

    int count = 0;
    size_t current_line_no = 0;
    char buffer[MAX_LINE_LENGTH];

    while (fgets(buffer, sizeof(buffer), fp)) {
        current_line_no++;
        buffer[strcspn(buffer, "\r\n")] = 0;
        if (buffer[0] == '\0') continue;

        snprintf(items[count].text, MAX_LINE_LENGTH, "%s", buffer);
        items[count].line_no = current_line_no;
        count++;

        if (count == CHUNK_SIZE) {
            process_chunk(items, count, filename, patterns, pattern_count, threshold,
                          show_sim, show_line_no, show_filename,
                          word_match, delims, delim_count, before_ctx, after_ctx,
                          json_output, utf8_mode, printed_any);
            count = 0;
        }
    }

    if (count > 0) {
        process_chunk(items, count, filename, patterns, pattern_count, threshold,
                      show_sim, show_line_no, show_filename,
                      word_match, delims, delim_count, before_ctx, after_ctx,
                      json_output, utf8_mode, printed_any);
    }

    free(items);
    if (filename) fclose(fp);
    return 0;
}

void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [-t threshold] [-f filename] [-j threads] [-e pattern]... [-d delim]... [-A num] [-B num] [-C num] [-J] [-s] [-n] [-w] [-u] [pattern] [file...]\n", prog);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  -t <float>   Similarity threshold between 0.0 and 1.0 (default: 0.6)\n");
    fprintf(stderr, "  -f <file>    Input file path (may also be passed as trailing arguments; reads stdin if omitted)\n");
    fprintf(stderr, "  -j <int>     Number of OpenMP worker threads (default: all cores)\n");
    fprintf(stderr, "  -e <string>  Search pattern (repeatable, max %d; if specified, positional args are files)\n", MAX_PATTERNS);
    fprintf(stderr, "  -d <string>  Delimiter string for field-level matching (repeatable, supports UTF-8; implies -w)\n");
    fprintf(stderr, "  -A <int>     Print NUM lines of trailing context after matching lines\n");
    fprintf(stderr, "  -B <int>     Print NUM lines of leading context before matching lines\n");
    fprintf(stderr, "  -C <int>     Print NUM lines of output context (sets both -A and -B)\n");
    fprintf(stderr, "  -J           Output matches as JSONL (newline-delimited JSON)\n");
    fprintf(stderr, "  -s           Prefix output with similarity score\n");
    fprintf(stderr, "  -n           Prefix output with line number (with -w/-d: line:col:word:)\n");
    fprintf(stderr, "  -w           Word match mode: check similarity against space-delimited words\n");
    fprintf(stderr, "  -u           UTF-8 mode: compute distance and column offsets by Unicode code points\n");
    fprintf(stderr, "  -h           Show this help message\n");
}

int main(int argc, char *argv[]) {
    const char *patterns[MAX_PATTERNS];
    int pattern_count = 0;
    const char *flag_filename = NULL;
    double threshold = 0.6;
    int show_similarity = 0;
    int show_line_no = 0;
    int word_match = 0;
    const char *delims[MAX_DELIMS];
    int delim_count = 0;
    int num_threads = 0;
    int before_ctx = 0;
    int after_ctx = 0;
    int json_output = 0;
    int utf8_mode = 0;

    int opt;
    while ((opt = getopt(argc, argv, "t:f:j:e:d:A:B:C:Jsnwuh")) != -1) {
        switch (opt) {
            case 't':
                threshold = atof(optarg);
                if (threshold < 0.0 || threshold > 1.0) {
                    fprintf(stderr, "Error: Threshold must be between 0.0 and 1.0.\n");
                    return 1;
                }
                break;
            case 'f':
                flag_filename = optarg;
                break;
            case 'j':
                num_threads = atoi(optarg);
                if (num_threads <= 0) {
                    fprintf(stderr, "Error: Thread count must be a positive integer.\n");
                    return 1;
                }
                break;
            case 'e':
                if (optarg[0] == '\0') {
                    fprintf(stderr, "Error: Pattern (-e) must not be empty.\n");
                    return 1;
                }
                if (pattern_count >= MAX_PATTERNS) {
                    fprintf(stderr, "Error: Too many patterns (max %d).\n", MAX_PATTERNS);
                    return 1;
                }
                patterns[pattern_count++] = optarg;
                break;
            case 'd':
                if (optarg[0] == '\0') {
                    fprintf(stderr, "Error: Delimiter (-d) must not be empty.\n");
                    return 1;
                }
                if (delim_count >= MAX_DELIMS) {
                    fprintf(stderr, "Error: Too many delimiters (max %d).\n", MAX_DELIMS);
                    return 1;
                }
                if (strcmp(optarg, "\\t") == 0) {
                    delims[delim_count++] = "\t";
                } else {
                    delims[delim_count++] = optarg;
                }
                word_match = 1;
                break;
            case 'A':
                after_ctx = atoi(optarg);
                if (after_ctx < 0) {
                    fprintf(stderr, "Error: Context lines (-A) must be a non-negative integer.\n");
                    return 1;
                }
                break;
            case 'B':
                before_ctx = atoi(optarg);
                if (before_ctx < 0) {
                    fprintf(stderr, "Error: Context lines (-B) must be a non-negative integer.\n");
                    return 1;
                }
                break;
            case 'C': {
                int ctx = atoi(optarg);
                if (ctx < 0) {
                    fprintf(stderr, "Error: Context lines (-C) must be a non-negative integer.\n");
                    return 1;
                }
                before_ctx = ctx;
                after_ctx = ctx;
                break;
            }
            case 'J':
                json_output = 1;
                break;
            case 's':
                show_similarity = 1;
                break;
            case 'n':
                show_line_no = 1;
                break;
            case 'w':
                word_match = 1;
                break;
            case 'u':
                utf8_mode = 1;
                break;
            case 'h':
                print_usage(argv[0]);
                return 0;
            default:
                print_usage(argv[0]);
                return 1;
        }
    }

    if (pattern_count == 0) {
        if (optind >= argc) {
            print_usage(argv[0]);
            return 1;
        }
        patterns[pattern_count++] = argv[optind++];
    }

    if (num_threads > 0) {
        omp_set_num_threads(num_threads);
    }

    int extra_files = argc - optind;
    int total_files = (flag_filename ? 1 : 0) + extra_files;
    int show_filename = (total_files > 1);
    int printed_any = 0;
    int exit_code = 0;

    if (total_files == 0) {
        exit_code = process_file(NULL, patterns, pattern_count, threshold,
                                 show_similarity, show_line_no, 0,
                                 word_match, delims, delim_count, before_ctx, after_ctx,
                                 json_output, utf8_mode, &printed_any);
    } else {
        if (flag_filename) {
            if (process_file(flag_filename, patterns, pattern_count, threshold,
                             show_similarity, show_line_no, show_filename,
                             word_match, delims, delim_count, before_ctx, after_ctx,
                             json_output, utf8_mode, &printed_any) != 0) {
                exit_code = 1;
            }
        }
        for (int i = optind; i < argc; i++) {
            if (process_file(argv[i], patterns, pattern_count, threshold,
                             show_similarity, show_line_no, show_filename,
                             word_match, delims, delim_count, before_ctx, after_ctx,
                             json_output, utf8_mode, &printed_any) != 0) {
                exit_code = 1;
            }
        }
    }

    return exit_code;
}