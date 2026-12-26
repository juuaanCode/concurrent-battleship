# Battleship

[![es](https://img.shields.io/badge/lang-es-red.svg)](/README-ES.md)

Battleship is an assignment from _Fundamentos de Sistemas Operativos_ (OS Fundamentals), a 2nd year subject of Computer Science at University of Valladolid. It was developed in colaboration with another student, Tomás Carretero and in Spanish.

Although the system is based on the famous "Battleship" game, the main purpose of this task was to learn how to manage threads in a UNIX environment, semaphores, shared memory, dynamic memory allocation...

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

## Simulation threads

Run `battleship INPUT OUTPUT BUFFER_SIZE SHIP_COUNT` with a file from
[inputfiles](inputfiles/). The CLI keeps both streams open until all threads
have joined. Each simulation owns its circular buffer and worker results.

The producer waits for space before writing each hit (`*`), miss (a literal
space), or healing token (`b1`, `b2`, `b3`). It skips invalid tokens and
writes the input counts before signaling the results collector.

Ship workers wait for available data and lock the read index to consume
one unit at a time. They return a slot to the producer once it is empty.
If healing units remain, they signal that the same slot is available again.
At end of input the producer queues a marker. Each worker leaves it in
place, wakes the next reader and publishes its result under the list lock.

The collector waits for the producer and one result signal per ship.
Thread scheduling affects who consumes each unit and the order in which
the collector removes results from the list. The [sample report](output.txt)
shows one possible run. Only active ships qualify for the top two places.
Lower scores (hits minus healing units) win, with lower ship IDs breaking ties.
