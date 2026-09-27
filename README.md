# fzgrep

A lightweight, OpenMP-parallelized fuzzy line matcher using Levenshtein distance. Built entirely on the C standard library with zero external runtime dependencies.

## Features

- **Zero External Dependencies**: Pure C implementation with OpenMP for multi-core parallelism.
- **MapReduce Processing**: Reads input in chunks, distributes edit distance computation across threads, and merges results sorted by similarity.
- **Pipeline Native**: Seamlessly processes standard input (`stdin`) or files (`-f`).
- **Configurable Parallelism**: Control worker threads with `-n` to match hardware constraints.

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

## Usage

```text
Usage: fzgrep [-t threshold] [-f filename] [-n threads] [-s] <pattern>

```

| Option | Description | Default |
| --- | --- | --- |
| `-t <float>` | Similarity threshold ($0.0$ - $1.0$) | `0.6` |
| `-f <file>` | Input file path (reads from `stdin` if omitted) | `stdin` |
| `-n <int>` | Number of OpenMP threads to use | Auto (all cores) |
| `-s` | Prefix matched lines with similarity score | Off |
| `-h` | Display usage information | - |

## Examples

### Pipeline filtering

Filter a list of packages or symbols with typo tolerance:

```bash
pacman -Ssq | fzgrep -t 0.7 "ripgrep"

```

### Multithreaded log inspection with scores

Search a file using 4 threads, showing similarity scores:

```bash
./build/fzgrep -f access.log -n 4 -t 0.5 -s "database_error"

```

### Piping from stdin

```bash
echo -e "apple\napplication\napricot\nbanana" | ./build/fzgrep -t 0.5 -s "appl"

```

```text
0.80	apple
0.57	application

```

## License

This project is licensed under the terms of the [GNU General Public License v2.0](LICENSE).
