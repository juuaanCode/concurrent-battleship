# Battleship

Battleship is a C simulation of the producer-consumer problem. Ships compete
for events from a shared queue. The ship with the lowest score wins.

Developed with Tomás Carretero for *Fundamentos de Sistemas Operativos*
(OS Fundamentals), a second-year Computer Science course at the University
of Valladolid.

## Build and test on Linux

Use CMake 3.20 or newer, a C17 compiler (GCC or Clang), and Python 3 for
the regression tests. The simulation requires POSIX threads and unnamed
POSIX semaphores shared between threads in the same process
(`sem_init` with `pshared` set to zero). Only Linux has been tested.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure --timeout 30
```

The executable is `build/battleship`. See [the regression notes](tests/README.md)
for sample inputs and sanitizer checks.

## Run a simulation

```text
battleship INPUT OUTPUT BUFFER_SIZE SHIP_COUNT
```

Choose a readable input file and a separate report path. The program
overwrites an existing report. Give the buffer capacity in token slots
and the number of ship threads as positive decimal integers. Both must fit
within `INT_MAX` and `SEM_VALUE_MAX`.

From the repository root, run [barrage.dat](inputfiles/barrage.dat) with
64 slots and three ships. Inspect the first and last lines of the report
to compare totals across runs.

```sh
./build/battleship inputfiles/barrage.dat build/report.txt 64 3
head -n 1 build/report.txt
tail -n 5 build/report.txt
```

```text
Producer: 85 valid tokens, 15 invalid tokens, total: 100
================== SUMMARY ==================
	Total hits: 68
	Total misses: 6
	Total healing units: 19
	Total units consumed: 93
```

The [full sample report](output.txt) also shows individual ships and
rankings. Scheduling can change the order of results, the distribution
of units and even the winner. The totals stay the same.

## Tokens and scoring

The producer reads bytes in order. Spaces count, including leading and
trailing spaces.

| Input | Units consumed | Effect on score |
| --- | --- | --- |
| `*` | One hit | +1 |
| Literal space | One miss | 0 |
| `b1`, `b2`, `b3` | One, two or three healing units | −1 per unit |

A `b` consumes the next byte even if the pair is invalid. The producer
counts `b4` or a trailing `b` as one invalid token. It also counts each
other unrecognized byte, including a newline, as invalid. Invalid tokens
never enter the queue.

For example, `* b3` contains three valid tokens but supplies five units
(one hit, one miss and three healing units). Different ships can share
the healing units from a single token.

Each ship scores **hits minus healing units**. A ship that consumed even
one miss qualifies. Ships with no units appear in the report but cannot
place. The lowest score wins, with ties going to the lower ship ID.
One active ship wins without a runner-up. With no active ships, the
collector skips both places.

## Synchronization

Solid arrows show data flow. Dotted arrows show semaphore signals.

```mermaid
flowchart TD
    I[Input file] --> P[Producer]
    P -->|Tokens and end marker| B[Circular buffer]
    B -->|Unit or end marker| S[Ship threads]
    S -.->|space| P
    S -->|One result per ship| C[Results collector]
    P -.->|producer_done| C
    P -->|Token counts| O[Report]
    C -->|Ship results and summary| O
```

The producer waits for a free slot before writing. A semaphore counts
available entries, and a lock lets only one ship update the read index
at a time. A ship returns a slot to the producer when it consumes the last
unit. If healing units remain, it signals availability again and leaves
the read index in place.

At end of input, each ship leaves the end marker in the queue, wakes the
next reader and publishes its result under a list lock. The collector
waits for the producer to write its counts and for one result signal per
ship. The main thread joins the threads before closing the files.

## Failures

The program reports errors on standard error and exits with a nonzero
status for missing or invalid arguments, inaccessible files, I/O errors
or insufficient resources to start the simulation. It rejects input and
output paths that identify the same file, including hard links and
symbolic links. A failed run can leave an incomplete report.
