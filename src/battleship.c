#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct ship_result {
    long long hits, misses, healing;
    int id;
    struct ship_result *next;
};

struct bounded_buffer {
    char *slots;
    int capacity, read_index, write_index;
    sem_t space, available, read_lock;
};

// The CLI owns the streams. simulate owns the slots, workers and semaphores
// until all started threads have joined. Results live inside the workers.
struct simulation {
    FILE *input, *output;
    struct bounded_buffer queue;
    int ship_count;
    sem_t producer_done, result_ready, results_lock;
    struct ship_result *results;
    bool processed, reported;
};

struct worker {
    struct simulation *sim;
    struct ship_result result;
};

// A broken synchronization primitive makes further coordination unsafe.
static void wait_for(sem_t *sem) {
    while (sem_wait(sem) == -1) {
        if (errno != EINTR) {
            perror("sem_wait");
            _Exit(EXIT_FAILURE);
        }
    }
}

static void post(sem_t *sem) {
    if (sem_post(sem) == -1) {
        perror("sem_post");
        _Exit(EXIT_FAILURE);
    }
}

// Only the producer advances the write index.
static void enqueue(struct bounded_buffer *queue, char token) {
    wait_for(&queue->space);
    queue->slots[queue->write_index] = token;
    queue->write_index = (queue->write_index + 1) % queue->capacity;
    post(&queue->available);
}

// Leave the end marker and any remaining healing units at the head.
static char consume(struct bounded_buffer *queue) {
    wait_for(&queue->available);
    wait_for(&queue->read_lock);
    char token = queue->slots[queue->read_index];
    bool reuse = token == 'f' || token == '2' || token == '3';
    if (!reuse)
        queue->read_index = (queue->read_index + 1) % queue->capacity;
    else if (token != 'f')
        queue->slots[queue->read_index]--;
    post(&queue->read_lock);
    post(reuse ? &queue->available : &queue->space);
    return token;
}

static void *producer(void *arg) {
    struct simulation *sim = arg;
    long long valid = 0, invalid = 0;
    int token;
    while ((token = getc(sim->input)) != EOF) {
        if (token == 'b') {
            token = getc(sim->input);
            if (token < '1' || token > '3') {
                invalid++;
                continue;
            }
        } else if (token != '*' && token != ' ') {
            invalid++;
            continue;
        }
        enqueue(&sim->queue, (char)token);
        valid++;
    }
    enqueue(&sim->queue, 'f');
    if (ferror(sim->input)) {
        perror("Reading input");
    } else if (fprintf(sim->output,
                       "Producer: %lld valid tokens, %lld invalid tokens, "
                       "total: %lld\n",
                       valid, invalid, valid + invalid) < 0 ||
               fflush(sim->output) != 0) {
        perror("Writing header");
    } else {
        sim->processed = true;
    }
    post(&sim->producer_done);
    return NULL;
}

static void *ship_worker(void *arg) {
    struct worker *worker = arg;
    struct simulation *sim = worker->sim;
    struct ship_result *result = &worker->result;
    char token;
    while ((token = consume(&sim->queue)) != 'f') {
        if (token == '*')
            result->hits++;
        else if (token == ' ')
            result->misses++;
        else
            result->healing++;
    }
    wait_for(&sim->results_lock);
    result->next = sim->results;
    sim->results = result;
    post(&sim->results_lock);
    post(&sim->result_ready);
    return NULL;
}

static long long score(const struct ship_result *ship) { return ship->hits - ship->healing; }

static bool better(const struct ship_result *ship, const struct ship_result *other) {
    return !other || score(ship) < score(other) ||
           (score(ship) == score(other) && ship->id < other->id);
}

static bool print_ship(FILE *out, const char *label, const struct ship_result *ship) {
    return fprintf(out,
                   "%s: %d\n\tHits: %lld\n\tMisses: %lld\n"
                   "\tHealing units: %lld\n\tScore: %lld\n\n",
                   label, ship->id, ship->hits, ship->misses, ship->healing, score(ship)) >= 0;
}

static void *results_collector(void *arg) {
    struct simulation *sim = arg;
    wait_for(&sim->producer_done);
    if (!sim->processed)
        return NULL;

    FILE *out = sim->output;
    struct ship_result *first = NULL, *second = NULL;
    long long hits = 0, misses = 0, healing = 0;
    for (int i = 0; i < sim->ship_count; i++) {
        wait_for(&sim->result_ready);
        wait_for(&sim->results_lock);
        struct ship_result *ship = sim->results;
        sim->results = ship->next;
        post(&sim->results_lock);
        if (!print_ship(out, "Ship", ship))
            goto failed;
        hits += ship->hits;
        misses += ship->misses;
        healing += ship->healing;
        if (!ship->hits && !ship->misses && !ship->healing)
            continue;
        if (better(ship, first)) {
            second = first;
            first = ship;
        } else if (better(ship, second)) {
            second = ship;
        }
    }
    if ((first && !print_ship(out, "Winner", first)) ||
        (second && !print_ship(out, "Runner-up", second)) ||
        fprintf(out,
                "================== SUMMARY ==================\n"
                "\tTotal hits: %lld\n\tTotal misses: %lld\n"
                "\tTotal healing units: %lld\n\tTotal units consumed: %lld\n",
                hits, misses, healing, hits + misses + healing) < 0)
        goto failed;
    sim->reported = true;
    return NULL;
failed:
    perror("Writing results");
    return NULL;
}

static int parse_size(const char *text) {
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || *end || value <= 0 || value > INT_MAX || value > SEM_VALUE_MAX)
        return 0;
    return (int)value;
}

static FILE *open_output(FILE *input, const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT, 0666);
    if (fd < 0) {
        perror("Opening output");
        return NULL;
    }
    struct stat src, dst;
    if (fstat(fileno(input), &src) || fstat(fd, &dst)) {
        perror("Checking files");
    } else if (src.st_dev == dst.st_dev && src.st_ino == dst.st_ino) {
        fputs("Input and output must be different files\n", stderr);
    } else if (S_ISREG(dst.st_mode) && ftruncate(fd, 0)) {
        perror("Truncating output");
    } else {
        FILE *out = fdopen(fd, "w");
        if (out)
            return out;
        perror("Opening output stream");
    }
    if (close(fd))
        perror("Closing output");
    return NULL;
}

static bool start(pthread_t *id, void *(*run)(void *), void *arg) {
    int error = pthread_create(id, NULL, run, arg);
    if (error)
        fprintf(stderr, "pthread_create: %s\n", strerror(error));
    return error == 0;
}

static bool simulate(FILE *input, FILE *output, int capacity, int count) {
    struct simulation state = {
        .input = input, .output = output, .queue.capacity = capacity, .ship_count = count};
    struct simulation *sim = &state;
    size_t n = (size_t)count;
    if (n > SIZE_MAX / sizeof(struct worker) || n > SIZE_MAX / sizeof(pthread_t) - 2) {
        fputs("Too many ships\n", stderr);
        return false;
    }
    sem_t *sems[] = {&sim->queue.space,   &sim->queue.available, &sim->queue.read_lock,
                     &sim->producer_done, &sim->result_ready,    &sim->results_lock};
    unsigned values[] = {(unsigned)capacity, 0, 1, 0, 0, 1};
    size_t initialized = 0, started = 0;
    pthread_t *ids = calloc(n + 2, sizeof(*ids));
    struct worker *ships = calloc(n, sizeof(*ships));
    sim->queue.slots = malloc((size_t)capacity);
    if (!ids || !ships || !sim->queue.slots) {
        perror("Allocating simulation");
        goto cleanup;
    }
    for (; initialized < sizeof(sems) / sizeof(*sems); initialized++) {
        if (sem_init(sems[initialized], 0, values[initialized])) {
            perror("sem_init");
            goto cleanup;
        }
    }

    if (!start(&ids[started], results_collector, sim))
        goto cleanup;
    started++;
    for (int i = 0; i < count; i++) {
        ships[i].sim = sim;
        ships[i].result.id = i;
        if (!start(&ids[started], ship_worker, &ships[i]))
            goto startup_failed;
        started++;
    }
    if (!start(&ids[started], producer, sim))
        goto startup_failed;
    started++;
    goto join;

startup_failed:
    // The producer never ran. Release the workers and skip reporting.
    enqueue(&sim->queue, 'f');
    post(&sim->producer_done);
join:
    while (started) {
        int error = pthread_join(ids[--started], NULL);
        if (error) {
            fprintf(stderr, "pthread_join: %s\n", strerror(error));
            // An unjoined thread may still reference all shared resources.
            _Exit(EXIT_FAILURE);
        }
    }
cleanup:
    while (initialized) {
        if (sem_destroy(sems[--initialized])) {
            perror("sem_destroy");
            sim->reported = false;
        }
    }
    free(sim->queue.slots);
    free(ships);
    free(ids);
    return sim->reported;
}

int main(int argc, char **argv) {
    if (argc != 5) {
        fputs("Usage: battleship INPUT OUTPUT BUFFER_SIZE SHIP_COUNT\n", stderr);
        return EXIT_FAILURE;
    }
    int capacity = parse_size(argv[3]), count = parse_size(argv[4]);
    if (!capacity || !count) {
        fputs("Expected positive integer buffer size and ship count in range\n", stderr);
        return EXIT_FAILURE;
    }
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("signal");
        return EXIT_FAILURE;
    }
    FILE *input = fopen(argv[1], "r");
    if (!input) {
        perror("Opening input");
        return EXIT_FAILURE;
    }
    FILE *output = open_output(input, argv[2]);
    bool ok = false;
    if (output) {
        ok = simulate(input, output, capacity, count);
        if (fclose(output)) {
            perror("Closing output");
            ok = false;
        }
    }
    if (fclose(input)) {
        perror("Closing input");
        ok = false;
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
