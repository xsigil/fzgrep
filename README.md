# fzgrep

A lightweight, OpenMP-parallelized fuzzy line matcher using Levenshtein distance. Built entirely on the C standard library with zero external runtime dependencies.

## Features

- **Zero External Dependencies**: Pure C implementation with OpenMP for multi-core parallelism.
- **MapReduce Processing**: Reads input in chunks, distributes edit distance computation across threads, and merges results sorted by similarity.
- **Pipeline Native**: Seamlessly processes standard input (`stdin`) or files (`-f`).
- **Flexible Positioning**: Supports standard line numbering (`-n`) and tokenized sub-line position tracking (`line:col:word:`) with `-w`.
- **Configurable Parallelism**: Adjust worker threads using `-j` to match system resources.

## Build & Install

### Requirements
- GCC (with OpenMP support)
- GNU Make

### Build
```bash
make

```

The compiled binary will be placed at `build/fzgrep`.

### Install

Installs to `~/home-env-definitive/bin/fzgrep` by default:

```bash
make install

```

To install elsewhere (e.g., `/usr/local/bin`):

```bash
make install PREFIX=/usr/local

```

### Run Tests

```bash
make test

```

## Usage

```text
Usage: fzgrep [-t threshold] [-f filename] [-j threads] [-s] [-n] [-w] <pattern>

```

| Option | Description | Default |
| --- | --- | --- |
| `-t <float>` | Similarity threshold (`0.0` - `1.0`) | `0.6` |
| `-f <file>` | Input file path (reads from `stdin` if omitted) | `stdin` |
| `-j <int>` | Number of OpenMP worker threads | Auto (all cores) |
| `-s` | Prefix matched lines with similarity score | Off |
| `-n` | Prefix output with line number (standard `line:` or `line:col:word:` with `-w`) | Off |
| `-w` | Word match mode: check similarity against individual space-delimited words | Off |
| `-h` | Display usage information | - |

## Examples

### Pipeline filtering

Filter a list of packages or symbols with typo tolerance:

```bash
pacman -Ssq | fzgrep -t 0.7 "ripgrep"

```

### Piping from stdin with scores

```bash
echo -e "apple\napplication\napricot\nbanana" | ./build/fzgrep -t 0.5 -s "appl"

```

```text
0.80	apple
0.57	application

```

### Line numbering (`-n`)

Prefix results with 1-based line numbers:

```bash
echo -e "first\nsecond\nappl" | ./build/fzgrep -n -t 0.7 "apple"

```

```text
3:appl

```

### Word match mode with coordinates (`-w` and `-n`)

Search inside long lines against individual words, showing exact positions (`line:col:word:content`):

```bash
echo "hello everyone" | ./build/fzgrep -n -w -t 0.3 "eve"

```

```text
1:7:2:hello everyone

```

Combine with `-s` to display similarity score alongside coordinates:

```bash
echo "hello everyone" | ./build/fzgrep -s -n -w -t 0.3 "eve"

```

```text
0.38	1:7:2:hello everyone

```

### Multithreaded file search (`-j`)

Search a large log file utilizing 4 parallel worker threads:

```bash
./build/fzgrep -f access.log -j 4 -t 0.7 "database_error"

```

## License

This project is licensed under the terms of the [GNU General Public License v2.0](https://www.google.com/search?q=LICENSE&utm_source=gemini).

