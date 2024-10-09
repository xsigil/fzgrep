#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE_LENGTH 2048

// Function to find the minimum of three values
int min(int x, int y, int z) {
    if (x < y && x < z) return x;
    if (y < x && y < z) return y;
    return z;
}

// Returns a size_t, depicting the difference between `a` and `b`.
size_t levenshtein_n(const char *a, const size_t length, const char *b, const size_t bLength) {
  if (a == b) return 0;
  if (length == 0) return bLength;
  if (bLength == 0) return length;

  size_t *cache = calloc(length, sizeof(size_t));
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
        ? bDistance > result
          ? result + 1
          : bDistance
        : bDistance > distance
          ? distance + 1
          : bDistance;
    }
  }

  free(cache);
  return result;
}

size_t levenshtein(const char *a, const char *b) {
  const size_t length = strlen(a);
  const size_t bLength = strlen(b);

  return levenshtein_n(a, length, b, bLength);
}

double levenshtein_similarity(const char *str1, const char *str2) {
    int distance = levenshtein(str1, str2);
    int max_length = strlen(str1) > strlen(str2) ? strlen(str1) : strlen(str2);
    return 1.0 - ((double)distance / max_length);
}

// Function to process each line, compare, and print if over threshold
void process_lines(FILE *fp, const char *compare_string, double threshold, int show_similarity) {
    char line[MAX_LINE_LENGTH];
    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\n")] = 0;

        if (strlen(line) == 0) continue;

        double similarity = levenshtein_similarity(compare_string, line);
        if (similarity > threshold) {
            if (show_similarity) {
                printf("Similarity: %.2f\t", similarity);
            }
            printf("%s\n", line);
        }
    }
}

int main(int argc, char *argv[]) {
    const char *compare_string = NULL;
    const char *filename = NULL;
    double threshold = -1;
    int show_similarity = 0;

    int opt;
    while ((opt = getopt(argc, argv, "t:f:s")) != -1) {
        switch (opt) {
            case 't':
                threshold = atof(optarg);
                if (threshold < 0) {
                    fprintf(stderr, "Error: Threshold must be a non-negative value.\n");
                    return 1;
                }
                break;
            case 'f':
                filename = optarg;
                break;
            case 's':
                show_similarity = 1;
                break;
            default:
                fprintf(stderr, "Usage: %s -t threshold [-f filename] [-s] string_to_compare\n", argv[0]);
                return 1;
        }
    }

    if (threshold < 0 || optind >= argc) {
        fprintf(stderr, "Usage: %s -t threshold [-f filename] [-s] string_to_compare\n", argv[0]);
        return 1;
    }

    compare_string = argv[optind];

    FILE *fp = stdin;
    if (filename) {
        fp = fopen(filename, "r");
        if (!fp) {
            perror("Failed to open file");
            return 1;
        }
    }

    process_lines(fp, compare_string, threshold, show_similarity);

    if (filename) {
        fclose(fp);
    }

    return 0;
}

