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

struct lista {
    long long disparosRecibidos, disparosFallados, botiquines;
    int idNave;
    struct lista *siguiente;
};

struct argDisp {
    FILE *entrada, *salida;
    char *buffer;
    int tamanoBuffer;
    bool processed;
};

struct argNave {
    char *buffer;
    int tamanoBuffer;
    struct lista result;
};

struct argJuez {
    struct argDisp *producer;
    int numNaves;
    bool reported;
};

static sem_t bufferHayEspacio, bufferHayDato, mutexIndiceBuffer;
static sem_t disparadorFinaliza, naveFinaliza, mutexLista;
static int indiceLecturaBuffer;
static struct lista *datosNaves;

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

static void enqueue(struct argDisp *args, int index, char token) {
    wait_for(&bufferHayEspacio);
    args->buffer[index] = token;
    post(&bufferHayDato);
}

static void *disparador(void *arg) {
    struct argDisp *args = arg;
    long long valid = 0, invalid = 0;
    int index = 0, token;
    while ((token = getc(args->entrada)) != EOF) {
        if (token == 'b') {
            token = getc(args->entrada);
            if (token < '1' || token > '3') {
                invalid++;
                continue;
            }
        } else if (token != '*' && token != ' ') {
            invalid++;
            continue;
        }
        enqueue(args, index, (char)token);
        index = (index + 1) % args->tamanoBuffer;
        valid++;
    }
    enqueue(args, index, 'f');
    if (ferror(args->entrada)) {
        perror("Reading input");
    } else if (fprintf(args->salida,
                       "El disparador ha procesado: %lld tokens válidos y %lld tokens inválidos, "
                       "total: %lld\n",
                       valid, invalid, valid + invalid) < 0 ||
               fflush(args->salida) != 0) {
        perror("Writing header");
    } else {
        args->processed = true;
    }
    post(&disparadorFinaliza);
    return NULL;
}

static void *nave(void *arg) {
    struct argNave *args = arg;
    struct lista *result = &args->result;
    for (;;) {
        wait_for(&bufferHayDato);
        wait_for(&mutexIndiceBuffer);
        char token = args->buffer[indiceLecturaBuffer];
        if (token == 'f') {
            // Leave the end marker available for every remaining worker.
            post(&mutexIndiceBuffer);
            post(&bufferHayDato);
            break;
        }
        if (token == '*')
            result->disparosRecibidos++;
        else if (token == ' ')
            result->disparosFallados++;
        else
            result->botiquines++;

        if (token == '2' || token == '3') {
            args->buffer[indiceLecturaBuffer]--;
            post(&mutexIndiceBuffer);
            post(&bufferHayDato);
        } else {
            indiceLecturaBuffer = (indiceLecturaBuffer + 1) % args->tamanoBuffer;
            post(&mutexIndiceBuffer);
            post(&bufferHayEspacio);
        }
    }
    wait_for(&mutexLista);
    result->siguiente = datosNaves;
    datosNaves = result;
    post(&mutexLista);
    post(&naveFinaliza);
    return NULL;
}

static long long score(const struct lista *ship) {
    return ship->disparosRecibidos - ship->botiquines;
}

static bool better(const struct lista *ship, const struct lista *other) {
    return !other || score(ship) < score(other) ||
           (score(ship) == score(other) && ship->idNave < other->idNave);
}

static bool print_ship(FILE *out, const char *label, const struct lista *ship) {
    return fprintf(out,
                   "%s: %d\n\tDisparos recibidos: %lld\n\tDisparos fallados: %lld\n"
                   "\tBotiquines obtenidos: %lld\n\tPuntuación: %lld\n\n",
                   label, ship->idNave, ship->disparosRecibidos, ship->disparosFallados,
                   ship->botiquines, score(ship)) >= 0;
}

static void *juez(void *arg) {
    struct argJuez *args = arg;
    wait_for(&disparadorFinaliza);
    if (!args->producer->processed)
        return NULL;

    FILE *out = args->producer->salida;
    struct lista *first = NULL, *second = NULL;
    long long hits = 0, misses = 0, healing = 0;
    for (int i = 0; i < args->numNaves; i++) {
        wait_for(&naveFinaliza);
        wait_for(&mutexLista);
        struct lista *ship = datosNaves;
        datosNaves = ship->siguiente;
        post(&mutexLista);
        if (!print_ship(out, "Nave", ship))
            goto failed;
        hits += ship->disparosRecibidos;
        misses += ship->disparosFallados;
        healing += ship->botiquines;
        if (!ship->disparosRecibidos && !ship->disparosFallados && !ship->botiquines)
            continue;
        if (better(ship, first)) {
            second = first;
            first = ship;
        } else if (better(ship, second)) {
            second = ship;
        }
    }
    if ((first && !print_ship(out, "Nave Ganadora", first)) ||
        (second && !print_ship(out, "Nave Subcampeona", second)) ||
        fprintf(out,
                "================== RESUMEN ==================\n"
                "\tDisparos recibidos Totales: %lld\n\tDisparos fallados Totales: %lld\n"
                "\tBotiquines obtenidos Totales: %lld\n\tTotal de tokens emitidos: %lld\n",
                hits, misses, healing, hits + misses + healing) < 0)
        goto failed;
    args->reported = true;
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

static bool simulate(struct argDisp *producer, int count) {
    size_t n = (size_t)count;
    if (n > SIZE_MAX / sizeof(struct argNave) || n > SIZE_MAX / sizeof(pthread_t) - 2) {
        fputs("Too many ships\n", stderr);
        return false;
    }
    struct argJuez judge = {producer, count, false};
    sem_t *sems[] = {&bufferHayEspacio,   &bufferHayDato, &mutexIndiceBuffer,
                     &disparadorFinaliza, &naveFinaliza,  &mutexLista};
    unsigned values[] = {(unsigned)producer->tamanoBuffer, 0, 1, 0, 0, 1};
    size_t initialized = 0, started = 0;
    pthread_t *ids = calloc(n + 2, sizeof(*ids));
    struct argNave *ships = calloc(n, sizeof(*ships));
    producer->buffer = malloc((size_t)producer->tamanoBuffer);
    if (!ids || !ships || !producer->buffer) {
        perror("Allocating simulation");
        goto cleanup;
    }
    for (; initialized < sizeof(sems) / sizeof(*sems); initialized++) {
        if (sem_init(sems[initialized], 0, values[initialized])) {
            perror("sem_init");
            goto cleanup;
        }
    }

    if (!start(&ids[started], juez, &judge))
        goto cleanup;
    started++;
    for (int i = 0; i < count; i++) {
        ships[i].buffer = producer->buffer;
        ships[i].tamanoBuffer = producer->tamanoBuffer;
        ships[i].result.idNave = i;
        if (!start(&ids[started], nave, &ships[i]))
            goto startup_failed;
        started++;
    }
    if (!start(&ids[started], disparador, producer))
        goto startup_failed;
    started++;
    goto join;

startup_failed:
    // The producer never ran. Release the workers and skip reporting.
    enqueue(producer, 0, 'f');
    post(&disparadorFinaliza);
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
            judge.reported = false;
        }
    }
    free(producer->buffer);
    free(ships);
    free(ids);
    return judge.reported;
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
        struct argDisp producer = {input, output, NULL, capacity, false};
        ok = simulate(&producer, count);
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
