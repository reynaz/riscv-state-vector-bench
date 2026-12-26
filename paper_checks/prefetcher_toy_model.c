// prefetcher_toy_model.c - which simple stream/stride prefetcher reproduces the board?
//
// Runs the access patterns of pf_probe through a small prefetcher model, varies its parameters and
// prints the settings whose fraction of non-prefetched lines is closest to the measurement. The
// model ignores timing and cache capacity: it only counts lines that were not prefetched in time.
//
// Build: gcc -O3 prefetcher_toy_model.c -o prefetcher_toy_model -lm
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VECTOR_LINES (1 << 17)         // 8 MiB, as for n = 20
#define TOTAL_LINES (VECTOR_LINES * 4) // room for the longest stride test
#define LINES_PER_PAGE 64
#define MAX_STREAMS 32
#define MAX_STRIDE_ACCESSES 8000
#define BEST_COUNT 8
#define COUNT(array) (int)(sizeof(array) / sizeof((array)[0]))

// Parameters of the model
typedef struct {
    int streams;      // entries in the stream table
    int threshold;    // equal strides needed before prefetching starts
    int distance;     // lines (strides) prefetched ahead
    int cross_page;   // 1: prefetches may leave the 4 KiB page
    int match_window; // an access within this many lines belongs to an existing stream
    int max_stride;   // largest stride (in lines) that is prefetched
} Params;

typedef struct {
    long last_line;
    long stride;
    int confidence;
    long last_use; // 0: entry is free
} Stream;

// The measured patterns: board value = fraction of lines that were not prefetched
typedef enum { PAIR, RUNS, STRIDE } Pattern;
static const struct {
    Pattern pattern;
    long argument; // PAIR: qubit, RUNS: run length in lines, STRIDE: stride in lines
    double board;
} targets[] = {
    {PAIR, 5, .01},  {PAIR, 6, .01},  {PAIR, 7, .29},  {PAIR, 8, .60}, {PAIR, 10, .08},
    {PAIR, 11, .08}, {RUNS, 2, .0},   {RUNS, 4, .01},  {RUNS, 8, .34}, {RUNS, 16, .09},
    {RUNS, 32, .53}, {STRIDE, 16, 0}, {STRIDE, 48, 1},
};
#define TARGET_COUNT COUNT(targets)

typedef struct {
    double error; // sum of squared differences to the board
    Params params;
    double missed[TARGET_COUNT];
} Result;

static Params params;
static Stream streams[MAX_STREAMS];
static unsigned char present[TOTAL_LINES];
static long now, misses, accesses;

static void reset(void) {
    memset(present, 0, sizeof present);
    memset(streams, 0, sizeof streams);
    now = misses = accesses = 0;
}

// The stream this access belongs to: an exact stride match, or the closest one in the same page
static Stream *find_stream(long line) {
    Stream *best = NULL;
    long best_distance = 1000000000;
    for (int i = 0; i < params.streams; i++) {
        Stream *s = &streams[i];
        if (!s->last_use) continue;
        long distance;
        if (s->confidence >= 1 && line == s->last_line + s->stride) {
            distance = -1;
        } else {
            distance = labs(line - s->last_line);
            int same_page = line / LINES_PER_PAGE == s->last_line / LINES_PER_PAGE;
            if (distance > params.match_window || !same_page) continue;
        }
        if (distance < best_distance) {
            best_distance = distance;
            best = s;
        }
    }
    return best;
}

static Stream *least_recently_used(void) {
    Stream *oldest = &streams[0];
    for (int i = 1; i < params.streams; i++)
        if (streams[i].last_use < oldest->last_use) oldest = &streams[i];
    return oldest;
}

static void prefetch_ahead(long line, long stride) {
    for (int k = 1; k <= params.distance; k++) {
        long next = line + k * stride;
        if (next < 0 || next >= TOTAL_LINES) break;
        if (!params.cross_page && next / LINES_PER_PAGE != line / LINES_PER_PAGE) break;
        present[next] = 1;
    }
}

static void access_line(long line) {
    accesses++;
    now++;
    if (!present[line]) misses++;
    present[line] = 1;

    Stream *s = find_stream(line);
    if (!s) {
        *least_recently_used() = (Stream){.last_line = line, .last_use = now};
        return;
    }
    s->last_use = now;
    long stride = line - s->last_line;
    if (stride == 0) return;
    if (stride == s->stride) {
        s->confidence++;
    } else {
        s->stride = stride;
        s->confidence = 1;
    }
    s->last_line = line;
    if (s->confidence >= params.threshold && labs(stride) <= params.max_stride)
        prefetch_ahead(line, stride);
}

static double run_pattern(Pattern pattern, long argument) {
    reset();
    if (pattern == STRIDE) {
        for (long i = 0; i * argument < VECTOR_LINES * 2 && i < MAX_STRIDE_ACCESSES; i++)
            access_line(i * argument);
    } else {
        // PAIR: lines i and i + 2^q of the gate loop. RUNS: only the first of the two streams.
        long run = pattern == PAIR ? (1L << argument) / 8 : argument;
        for (long base = 0; base < VECTOR_LINES / 4; base += 2 * run) {
            for (long i = 0; i < run; i++) {
                access_line(base + i);
                if (pattern == PAIR) access_line(base + i + run);
            }
        }
    }
    return (double)misses / accesses;
}

static Result evaluate(void) {
    Result result = {.params = params};
    for (int i = 0; i < TARGET_COUNT; i++) {
        result.missed[i] = run_pattern(targets[i].pattern, targets[i].argument);
        result.error += pow(result.missed[i] - targets[i].board, 2);
    }
    return result;
}

static void insert_sorted(Result *best, Result result) {
    for (int i = 0; i < BEST_COUNT; i++) {
        if (result.error < best[i].error) {
            memmove(&best[i + 1], &best[i], (BEST_COUNT - 1 - i) * sizeof *best);
            best[i] = result;
            return;
        }
    }
}

int main(void) {
    static const int stream_counts[] = {4, 8, 16};
    static const int distances[] = {1, 2, 4, 6, 8, 12, 16, 20, 24, 32};
    static const int windows[] = {1, 4, 8, 16, 24, 32, 63};
    static const int max_strides[] = {16, 24, 32};

    Result best[BEST_COUNT];
    for (int i = 0; i < BEST_COUNT; i++)
        best[i].error = 1e9;
    long model_count = 0;
    for (int a = 0; a < COUNT(stream_counts); a++)
        for (int threshold = 1; threshold <= 3; threshold++)
            for (int d = 0; d < COUNT(distances); d++)
                for (int cross_page = 0; cross_page <= 1; cross_page++)
                    for (int w = 0; w < COUNT(windows); w++)
                        for (int m = 0; m < COUNT(max_strides); m++) {
                            params = (Params){stream_counts[a], threshold,  distances[d],
                                              cross_page,       windows[w], max_strides[m]};
                            insert_sorted(best, evaluate());
                            model_count++;
                        }

    printf("%ld models, fraction of lines not prefetched\n", model_count);
    printf("error  streams threshold distance cross_page window max_stride"
           " | pair q=5 6 7 8 10 11 | runs of 128 256 512 1K 2K bytes | stride 1K 3K\n");
    printf("board  |");
    for (int i = 0; i < TARGET_COUNT; i++)
        printf(" %.2f", targets[i].board);
    printf("\n");
    for (int i = 0; i < BEST_COUNT; i++) {
        Params p = best[i].params;
        printf("%.3f  %d %d %d %d %d %d |", best[i].error, p.streams, p.threshold, p.distance,
               p.cross_page, p.match_window, p.max_stride);
        for (int j = 0; j < TARGET_COUNT; j++)
            printf(" %.2f", best[i].missed[j]);
        printf("\n");
    }
    return 0;
}
