/*
 * fzgrep - A lightweight OpenMP-parallelized fuzzy line matcher
 * Copyright (C) 2026 Your Name <your.email@example.com>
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

typedef struct {
    char text[MAX_LINE_LENGTH];
    size_t line_no;
} LineItem;

typedef struct {
    char line[MAX_LINE_LENGTH];
    double similarity;
    size_t line_no;
    size_t col_no;
    size_t word_no;
} MatchResult;

typedef struct {
    double similarity;
    size_t col_no;
    size_t word_no;
} WordMatchInfo;

/*
 * Levenshtein distance computation using dynamic single-row caching.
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

double levenshtein_similarity(const char *str1, const char *str2) {
    size_t len1 = strlen(str1);
    size_t len2 = strlen(str2);
    if (len1 == 0 && len2 == 0) return 1.0;

    size_t distance = levenshtein_n(str1, len1, str2, len2);
    size_t max_len = len1 > len2 ? len1 : len2;

    return 1.0 - ((double)distance / (double)max_len);
}

/*
 * Splits the line into tokens, finds the maximum similarity,
 * and records the 1-based column position and word index.
 */
WordMatchInfo tokenized_similarity(const char *pattern, const char *line) {
    WordMatchInfo best = {0.0, 1, 1};
    size_t word_idx = 0;
    size_t i = 0;
    size_t len = strlen(line);

    while (i < len) {
        while (i < len && (line[i] == ' ' || line[i] == '\t')) {
            i++;
        }
        if (i >= len) break;

        size_t start_col = i + 1;
        word_idx++;

        size_t start = i;
        while (i < len && line[i] != ' ' && line[i] != '\t') {
            i++;
        }
        size_t token_len = i - start;

        char token[MAX_LINE_LENGTH];
        if (token_len >= MAX_LINE_LENGTH) token_len = MAX_LINE_LENGTH - 1;
        memcpy(token, &line[start], token_len);
        token[token_len] = '\0';

        double sim = levenshtein_similarity(pattern, token);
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

void process_chunk(LineItem *items, int count, const char *pattern, double threshold,
                   int show_sim, int show_line_no, int word_match) {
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
                double sim;
                size_t col_no = 1;
                size_t word_no = 1;

                if (word_match) {
                    WordMatchInfo info = tokenized_similarity(pattern, items[i].text);
                    sim = info.similarity;
                    col_no = info.col_no;
                    word_no = info.word_no;
                } else {
                    sim = levenshtein_similarity(pattern, items[i].text);
                }

                if (sim >= threshold) {
                    snprintf(local_results[local_count].line, MAX_LINE_LENGTH, "%s", items[i].text);
                    local_results[local_count].similarity = sim;
                    local_results[local_count].line_no = items[i].line_no;
                    local_results[local_count].col_no = col_no;
                    local_results[local_count].word_no = word_no;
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

    for (int i = 0; i < match_count; i++) {
        if (show_sim) {
            printf("%.2f\t", results[i].similarity);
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
    }

    free(results);
}

void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [-t threshold] [-f filename] [-j threads] [-s] [-n] [-w] <pattern>\n", prog);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  -t <float>   Similarity threshold between 0.0 and 1.0 (default: 0.6)\n");
    fprintf(stderr, "  -f <file>    Input file path (reads from stdin if omitted)\n");
    fprintf(stderr, "  -j <int>     Number of OpenMP worker threads (default: all cores)\n");
    fprintf(stderr, "  -s           Prefix output with similarity score\n");
    fprintf(stderr, "  -n           Prefix output with line number (with -w: line:col:word:)\n");
    fprintf(stderr, "  -w           Word match mode: check similarity against space-delimited words\n");
    fprintf(stderr, "  -h           Show this help message\n");
}

int main(int argc, char *argv[]) {
    const char *compare_string = NULL;
    const char *filename = NULL;
    double threshold = 0.6;
    int show_similarity = 0;
    int show_line_no = 0;
    int word_match = 0;
    int num_threads = 0;

    int opt;
    while ((opt = getopt(argc, argv, "t:f:j:snwh")) != -1) {
        switch (opt) {
            case 't':
                threshold = atof(optarg);
                if (threshold < 0.0 || threshold > 1.0) {
                    fprintf(stderr, "Error: Threshold must be between 0.0 and 1.0.\n");
                    return 1;
                }
                break;
            case 'f':
                filename = optarg;
                break;
            case 'j':
                num_threads = atoi(optarg);
                if (num_threads <= 0) {
                    fprintf(stderr, "Error: Thread count must be a positive integer.\n");
                    return 1;
                }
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
            case 'h':
                print_usage(argv[0]);
                return 0;
            default:
                print_usage(argv[0]);
                return 1;
        }
    }

    if (optind >= argc) {
        print_usage(argv[0]);
        return 1;
    }
    compare_string = argv[optind];

    if (num_threads > 0) {
        omp_set_num_threads(num_threads);
    }

    FILE *fp = filename ? fopen(filename, "r") : stdin;
    if (!fp) {
        perror("Failed to open input");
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
            process_chunk(items, count, compare_string, threshold, show_similarity, show_line_no, word_match);
            count = 0;
        }
    }

    if (count > 0) {
        process_chunk(items, count, compare_string, threshold, show_similarity, show_line_no, word_match);
    }

    free(items);
    if (filename) fclose(fp);
    return 0;
}
