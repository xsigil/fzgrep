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
#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <omp.h>

#define MAX_LINE_LENGTH 2048
#define CHUNK_SIZE 8192

typedef struct {
    char line[MAX_LINE_LENGTH];
    double similarity;
} MatchResult;

// --- Levenshtein 計算エンジン ---
size_t levenshtein_n(const char *a, const size_t length, const char *b, const size_t bLength) {
    if (a == b) return 0;
    if (length == 0) return bLength;
    if (bLength == 0) return length;

    size_t *cache = calloc(length, sizeof(size_t));
    size_t index = 0, bIndex = 0, distance, bDistance, result;
    char code;

    while (index < length) { cache[index] = index + 1; index++; }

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
    int distance = levenshtein_n(str1, strlen(str1), str2, strlen(str2));
    int max_length = strlen(str1) > strlen(str2) ? strlen(str1) : strlen(str2);
    if (max_length == 0) return 1.0;
    return 1.0 - ((double)distance / max_length);
}

// Reduce用ソート比較関数（類似度降順）
int compare_results(const void *a, const void *b) {
    double diff = ((MatchResult *)b)->similarity - ((MatchResult *)a)->similarity;
    return (diff > 0) - (diff < 0);
}

// チャンク単位の MapReduce 処理
void process_chunk(char lines[][MAX_LINE_LENGTH], int count, const char *pattern, double threshold, int show_sim) {
    MatchResult *results = malloc(sizeof(MatchResult) * count);
    int match_count = 0;

    // --- MAP フェーズ: マルチスレッド並列計算 ---
    #pragma omp parallel
    {
        MatchResult *local_results = malloc(sizeof(MatchResult) * count);
        int local_count = 0;

        #pragma omp for nowait
        for (int i = 0; i < count; i++) {
            double sim = levenshtein_similarity(pattern, lines[i]);
            if (sim >= threshold) {
                snprintf(local_results[local_count].line, MAX_LINE_LENGTH, "%s", lines[i]);
                local_results[local_count].similarity = sim;
                local_count++;
            }
        }

        // --- REDUCE (集約) フェーズ ---
        #pragma omp critical
        {
            for (int i = 0; i < local_count; i++) {
                results[match_count++] = local_results[i];
            }
        }
        free(local_results);
    }

    // 類似度の高い順に整列
    qsort(results, match_count, sizeof(MatchResult), compare_results);

    // 出力
    for (int i = 0; i < match_count; i++) {
        if (show_sim) {
            printf("%.2f\t", results[i].similarity);
        }
        printf("%s\n", results[i].line);
    }

    free(results);
}

void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [-t threshold] [-f filename] [-n threads] [-s] <pattern>\n", prog);
}

int main(int argc, char *argv[]) {
    const char *compare_string = NULL;
    const char *filename = NULL;
    double threshold = 0.6;
    int show_similarity = 0;
    int num_threads = 0;

    int opt;
    while ((opt = getopt(argc, argv, "t:f:n:sh")) != -1) {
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
            case 'n':
                num_threads = atoi(optarg);
                if (num_threads <= 0) {
                    fprintf(stderr, "Error: Thread count must be a positive integer.\n");
                    return 1;
                }
                break;
            case 's':
                show_similarity = 1;
                break;
            case 'h':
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

    // スレッド数の設定（-n 指定時）
    if (num_threads > 0) {
        omp_set_num_threads(num_threads);
    }

    FILE *fp = filename ? fopen(filename, "r") : stdin;
    if (!fp) {
        perror("Failed to open input");
        return 1;
    }

    // チャンクバッファ
    char (*lines)[MAX_LINE_LENGTH] = malloc(sizeof(char) * CHUNK_SIZE * MAX_LINE_LENGTH);
    int count = 0;
    char buffer[MAX_LINE_LENGTH];

    while (fgets(buffer, sizeof(buffer), fp)) {
        buffer[strcspn(buffer, "\r\n")] = 0;
        if (buffer[0] == '\0') continue;

        snprintf(lines[count++], MAX_LINE_LENGTH, "%s", buffer);
        if (count == CHUNK_SIZE) {
            process_chunk(lines, count, compare_string, threshold, show_similarity);
            count = 0;
        }
    }

    if (count > 0) {
        process_chunk(lines, count, compare_string, threshold, show_similarity);
    }

    free(lines);
    if (filename) fclose(fp);
    return 0;
}
