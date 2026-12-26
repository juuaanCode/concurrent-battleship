# Linux simulation baseline

Run from the repository root with a C17 compiler and Python 3. Each small
fixture has a five-second timeout. The last loop runs the larger examples
separately and prints their producer and collector counts.

```sh
build=$(mktemp -d)
cc -std=c17 -Wall -Wextra -Wpedantic -pthread battleship.c -o "$build/battleship"
BATTLESHIP="$build/battleship" python3 tests/test_baseline.py
for input in inputfiles/*.dat; do
    timeout 120 "$build/battleship" "$input" "$build/report" 64 3 || break
    head -1 "$build/report"
    tail -4 "$build/report"
done
```

Observed on Linux at `ad60e61` with 64 buffer slots and three ships:

| Input | Valid | Invalid | Hits | Misses | Healing units | Total units |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| bombardeo.dat | 85 | 15 | 68 | 6 | 19 | 93 |
| bombardeolargo.dat | 11462108 | 1276374 | 9173756 | 1144035 | 1602095 | 11919886 |
| bombardeolargo2.dat | 11631243 | 2445477 | 9173755 | 1313171 | 1602095 | 12089021 |

The producer counts `b3` once. Workers consume three healing units from it.
A malformed pair such as `b4` counts as one invalid token, as does a final
`b`. Scheduling can change the distribution and order of worker results.
The tests check each worker ID once and compare aggregate counts. They
leave rankings unspecified because the current program reports winner
ID -1 when no ship consumes a token.

## Linux sanitizer checks

Run each configuration in its own build directory from the repository root.
The current simulation leaks memory, so the first CTest command is expected
to report leaks. Run the thread check separately even if the leak check fails.

```sh
CC=gcc cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all"
cmake --build build-asan --parallel
ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-asan --output-on-failure --timeout 30
```

```sh
CC=gcc cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_FLAGS="-fsanitize=thread -fno-omit-frame-pointer -fno-sanitize-recover=all"
cmake --build build-tsan --parallel
ctest --test-dir build-tsan --output-on-failure --timeout 30
```
