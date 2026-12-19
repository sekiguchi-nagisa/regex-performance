#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <getopt.h>
#include <errno.h>
#include <sys/stat.h>
#include <float.h>
#include <math.h>

#include "main.h"
#include "version.h"

static char* data = NULL;
static int data_len = 0;

// Global timeout setting (default 1 second)
double timeout_ms = 1000.0;

/* maximum number of engines / patterns / sets selectable with -e / -p / -s */
#define SELECT_MAX 64

struct engines {
    char * name;
    int (*find_all)(char* pattern, char* subject, int subject_len, int repeat, struct result * result);
};

static struct engines engines [] = {
#ifdef INCLUDE_CTRE
    {.name = "ctre",        .find_all = ctre_find_all},
#endif
#ifdef INCLUDE_BOOST
    {.name = "boost",        .find_all = boost_find_all},
#endif
#ifdef INCLUDE_CPPSTD
    {.name = "cppstd",        .find_all = cppstd_find_all},
#endif
#ifdef INCLUDE_PCRE2
    {.name = "pcre",        .find_all = pcre2_find_all},
    {.name = "pcre-jit",    .find_all = pcre2_jit_find_all},
#endif
#ifdef INCLUDE_RE2
    {.name = "re2",         .find_all = re2_find_all},
#endif
#ifdef INCLUDE_ONIGURUMA
    {.name = "onig",        .find_all = onig_find_all},
#endif
#ifdef INCLUDE_TRE
    {.name = "tre",         .find_all = tre_find_all},
#endif
#ifdef INCLUDE_HYPERSCAN
    {.name = "hscan",       .find_all = hs_find_all},
#endif
#ifdef INCLUDE_YARA
    {.name = "yara",        .find_all = yara_find_all},
#endif
#ifdef INCLUDE_RUST
    {.name = "rust_regex",  .find_all = rust_find_all},
    {.name = "rust_regrs",  .find_all = regress_find_all},
#endif
#ifdef INCLUDE_ARSH
    {.name = "arsh",        .find_all = arsh_find_all},
    {.name = "arsh-unopt",  .find_all = arsh_unopt_find_all},
#endif
#ifdef INCLUDE_SRELL
    {.name = "srell",       .find_all = srell_find_all},
#endif
#ifdef INCLUDE_QUICKJS
    {.name = "quickjs",     .find_all = quickjs_find_all},
#endif
#ifdef INCLUDE_HERMES
    {.name = "hermes",      .find_all = hermes_find_all},
#endif
#ifdef INCLUDE_NODEJS
    {.name = "nodejs",      .find_all = nodejs_find_all},
#endif
};

/* original pattern set, measured when no -p / -s option is given */
static char * default_regex [] = {
    "Twain",
    "(?i)Twain",
    "[a-z]shing",
    "Huck[a-zA-Z]+|Saw[a-zA-Z]+",
    "\\b\\w+nn\\b",
    "[a-q][^u-z]{13}x",
    "Tom|Sawyer|Huckleberry|Finn",
    "(?i)Tom|Sawyer|Huckleberry|Finn",
    ".{0,2}(Tom|Sawyer|Huckleberry|Finn)",
    ".{2,4}(Tom|Sawyer|Huckleberry|Finn)",
    "Tom.{10,25}river|river.{10,25}Tom",
    "[a-zA-Z]+ing",
    "\\s[a-zA-Z]{0,12}ing\\s",
    "([A-Za-z]awyer|[A-Za-z]inn)\\s",
    "[\"'][^\"']{0,30}[?!\\.][\"']",
    "\u221E|\u2713",
    "\\p{Sm}",                               // any mathematical symbol
    "(.*?,){13}z"
};

/*
 * ECMAScript / Unicode pattern set. The patterns are built on the `\p{...}` property escapes
 * together with back references (`\1`, `\k<name>`), lookaround, named groups and other
 * ECMAScript 2018+ syntax, so they exercise the Unicode property tables and the modern syntax of
 * the Unicode-aware engines (SRELL, QuickJS, Hermes, Node.js and PCRE2 in UTF mode). The patterns
 * stay within what those engines agree on; the ASCII-oriented engines (`std::regex`, most of
 * Boost.Regex, the CTRE/YARA pattern tables) cannot compile many of them, which is reported by
 * the harness as an unsupported pattern.
 */
static char * ecmascript_regex [] = {
    "\\p{L}+",                         // any letter
    "\\p{Lu}\\p{Ll}+",                 // a capitalised word
    "\\p{Lu}{2,}",                     // an acronym
    "\\p{Ll}\\p{Lu}",                  // camel case boundary
    "\\p{Nd}+",                        // any decimal digit run
    "\\p{Nd}+\\.\\p{Nd}+",             // decimal number
    "\\p{Zs}{3,}",                     // runs of horizontal white space
    "\\p{Pd}",                         // dash punctuation
    "\\p{Po}{2,}",                     // runs of other punctuation
    "\\p{Sc}",                         // currency symbol
    "\\p{Ps}\\p{Lu}\\p{Ll}+\\p{Pe}",   // parenthesised capitalised word
    "\\p{L}+\\p{Nd}+",                 // letter run followed by a digit run
    "\\p{L}{12,}",                     // long words
    "\\p{L}+ing",                      // words ending in 'ing'
    "\\b\\p{Lu}\\p{Ll}+\\b",           // capitalised word between word boundaries
    "\\p{Lu}[\\p{L}]*\\p{Lu}",         // word with two capitals
    "(?<=\\s)\\p{Lu}\\p{Ll}+",         // lookbehind: capitalised word after white space
    "(?<word>\\p{L}+)(?=\\s)",         // named group with lookahead
    "\\n\\p{Lu}\\p{Ll}+\\p{Zs}",       // capitalised word at the start of a line
    "(\\p{L})\\1",                     // a doubled letter
    "(\\p{L}{2})\\1",                  // a doubled two-letter sequence
    "(\\p{Nd})\\1",                    // a doubled digit
    "(?<ch>\\p{L})\\k<ch>",            // doubled letter via a named backreference
    "\\b(\\p{L}+)\\s+\\1\\b",          // the same word twice in a row
    "(\\p{L})(\\p{L})\\2\\1",          // a two-letter sequence mirrored
    "(\\p{L}{2})\\p{L}*\\1",           // a two-letter sequence repeated later in the word
    "(\\p{L})\\1\\p{L}*\\1",           // a letter repeated twice
    "\\b(\\p{L}{3,})\\b.{0,20}\\b\\1\\b",  // the same long word close by on the same line
};

/* the built-in pattern sets, selectable with -s */
struct pattern_sets {
    char * name;
    char ** regex;
    int count;
};

#define ARRAY_LEN(a) ((int) (sizeof(a) / sizeof(a[0])))

static struct pattern_sets pattern_sets [] = {
    {.name = "default",    .regex = default_regex,    .count = ARRAY_LEN(default_regex)},
    {.name = "ecmascript", .regex = ecmascript_regex, .count = ARRAY_LEN(ecmascript_regex)},
    /* special name: every pattern of the sets above */
    {.name = "all",        .regex = NULL,             .count = 0}
};

/* patterns selected with -s / -p (repeatable). the default set is used when both are empty */
static char * patterns [SELECT_MAX];
static int pattern_count = 0;

/* engines selected with -e (repeatable). every registered engine is used when empty */
static struct engines * selected_engines [SELECT_MAX];
static int selected_engine_count = 0;

static struct engines * find_engine(char const * name)
{
    int iter;

    for (iter = 0; iter < sizeof(engines)/sizeof(engines[0]); iter++) {
        if (strcmp(engines[iter].name, name) == 0) {
            return &engines[iter];
        }
    }
    return NULL;
}

static void print_engines(FILE * f)
{
    int iter;

    fprintf(f, "available engines:");
    for (iter = 0; iter < sizeof(engines)/sizeof(engines[0]); iter++) {
        fprintf(f, " %s", engines[iter].name);
    }
    fputc('\n', f);
}

static struct pattern_sets * find_pattern_set(char const * name)
{
    int iter;

    for (iter = 0; iter < ARRAY_LEN(pattern_sets); iter++) {
        if (strcmp(pattern_sets[iter].name, name) == 0) {
            return &pattern_sets[iter];
        }
    }
    return NULL;
}

static void print_pattern_sets(FILE * f)
{
    int iter;

    fprintf(f, "available pattern sets:");
    for (iter = 0; iter < ARRAY_LEN(pattern_sets); iter++) {
        fprintf(f, " %s", pattern_sets[iter].name);
    }
    fputc('\n', f);
}

/* append a pattern unless it is already selected, so repeating a set with -s or naming a
   pattern with -p does not measure it twice. Returns 1 if the pattern was added. */
static int add_pattern(char * pattern)
{
    int iter;

    for (iter = 0; iter < pattern_count; iter++) {
        if (strcmp(patterns[iter], pattern) == 0) {
            return 1;
        }
    }
    if (pattern_count == SELECT_MAX) {
        fprintf(stderr, "Too many patterns selected (max: %d).\n", SELECT_MAX);
        return -1;
    }
    patterns[pattern_count++] = pattern;
    return 1;
}

/* append every pattern of `set` (recursively for the special "all" set) */
static void add_pattern_set(struct pattern_sets * set)
{
    int iter;

    if (set->regex == NULL) { /* the special "all" set */
        for (iter = 0; iter < ARRAY_LEN(pattern_sets); iter++) {
            if (pattern_sets[iter].regex != NULL) {
                add_pattern_set(&pattern_sets[iter]);
            }
        }
        return;
    }
    for (iter = 0; iter < set->count; iter++) {
        if (add_pattern(set->regex[iter]) < 0) {
            exit(EXIT_FAILURE);
        }
    }
}

void cleanup_data(void)
{
    if (data) {
        free(data);
        data = NULL;
        data_len = 0;
    }
}

int load(char const * file_name)
{
    struct stat st;
    size_t bytes_read = 0;

    // Validate file exists and get size safely
    if (stat(file_name, &st) != 0) {
        fprintf(stderr, "Cannot stat file '%s': %s\n", file_name, strerror(errno));
        return -1;
    }

    // Check for reasonable file size (prevent huge allocations)
    if (st.st_size <= 0 || st.st_size > 1024 * 1024 * 1024) { // 1GB limit
        fprintf(stderr, "File '%s' has invalid size: %ld bytes\n", file_name, st.st_size);
        return -1;
    }

    FILE * f = fopen(file_name, "rb");
    if (!f) {
        fprintf(stderr, "Cannot open '%s': %s\n", file_name, strerror(errno));
        return -1;
    }

    data_len = st.st_size;
    data = (char*)malloc(data_len + 1);
    if (!data) {
        fprintf(stderr, "Cannot allocate %d bytes for file '%s': %s\n",
                data_len + 1, file_name, strerror(errno));
        fclose(f);
        return -1;
    }

    // Read file in chunks with proper bounds checking
    while (bytes_read < data_len) {
        size_t to_read = data_len - bytes_read;
        size_t chunk_size = fread(data + bytes_read, 1, to_read, f);

        if (chunk_size == 0) {
            if (feof(f)) {
                break; // End of file reached
            } else if (ferror(f)) {
                fprintf(stderr, "Error reading file '%s': %s\n", file_name, strerror(errno));
                cleanup_data();
                fclose(f);
                return -1;
            }
        }
        bytes_read += chunk_size;
    }

    fclose(f);

    // Verify we read the expected amount
    if (bytes_read != data_len) {
        fprintf(stderr, "Warning: Expected %d bytes, read %zu bytes from '%s'\n",
                data_len, bytes_read, file_name);
        data_len = bytes_read; // Adjust to actual size
    }

    data[data_len] = '\0'; // Null terminate

    // Convert line endings
    for (int i = 0; i < data_len; ++i) {
        if (data[i] == '\r') {
            data[i] = '\n';
        }
    }

    fprintf(stdout, "'%s' loaded. (Length: %d bytes)\n", file_name, data_len);
    return 0;
}

void find_all(char* pattern, char* subject, int subject_len, int repeat, struct result * engine_results)
{
    int iter;

    fprintf(stdout, "-----------------\nRegex: '%s'\n", pattern);

    for (iter = 0; iter < selected_engine_count; iter++) {
        struct engines * engine = selected_engines[iter];

        // Warmup for JIT engines
        if (needs_warmup(engine->name)) {
            struct result warmup_result = {0};
            int warmup_cycles = 3;
            engine->find_all(pattern, subject, subject_len, warmup_cycles, &warmup_result);
            // Warmup result is discarded
        }

        // Record baseline memory before engine execution
        record_memory_baseline(&(engine_results[iter]));

        int ret = engine->find_all(pattern, subject, subject_len, repeat, &(engine_results[iter]));

        // Record peak memory after engine execution
        record_memory_peak(&(engine_results[iter]));

        if (ret == -1) {
            engine_results[iter].time = 0;
            engine_results[iter].compile_time = 0;
            engine_results[iter].time_sd = 0;
            engine_results[iter].confidence_95_lower = 0;
            engine_results[iter].confidence_95_upper = 0;
            engine_results[iter].matches = 0;
            engine_results[iter].score = 0;
            engine_results[iter].samples_used = 0;
            engine_results[iter].mem_instance = 0;
            engine_results[iter].mem_runtime = 0;
            // Memory fields are already set by record_memory_peak
        } else if (ret == -2) {
            // Timeout occurred
            engine_results[iter].time = timeout_ms;
            engine_results[iter].time_sd = 0;
            engine_results[iter].confidence_95_lower = timeout_ms;
            engine_results[iter].confidence_95_upper = timeout_ms;
            engine_results[iter].matches = -1; // Indicate timeout
            engine_results[iter].score = 0;
            engine_results[iter].samples_used = 0;
            engine_results[iter].mem_instance = 0;
            engine_results[iter].mem_runtime = 0;
            printf("[%10s] time: TIMEOUT (>%.1f ms) compile: %.2f ms\n", engine->name, timeout_ms, engine_results[iter].compile_time);
        } else {
            printResult(engine->name, &(engine_results[iter]));
        }
    }

    // Note: Validation is now done in main() after all patterns are tested

    int score_points = 5;
    for (int top = 0; top < score_points; top++) {
        double best = 0;

        for (iter = 0; iter < selected_engine_count; iter++) {
            if (engine_results[iter].time > 0 &&
                engine_results[iter].score == 0 &&
                (best == 0 || best > engine_results[iter].time)) {
                best = engine_results[iter].time;
            }
        }

        for (iter = 0; iter < selected_engine_count; iter++) {
            if (engine_results[iter].time > 0 && best == engine_results[iter].time) {
                engine_results[iter].score = score_points;
            }
        }

        score_points--;
    }

}

int compare_doubles(const void *a, const void *b) {
    double da = *(const double*)a;
    double db = *(const double*)b;
    return (da > db) - (da < db);
}

void get_mean_and_derivation(double * times, uint32_t times_len, struct result * res)
{
    double mean, sd, var, sum = 0.0, sdev = 0.0;
    int32_t iter;
    uint32_t valid_count = times_len;

    if (times == NULL || res == NULL || times_len == 0) {
        return;
    }

    if (times_len == 1) {
        res->time = times[0];
        res->time_sd = 0;
        return;
    }

    // Create a copy for outlier detection
    double *sorted_times = malloc(times_len * sizeof(double));
    if (!sorted_times) {
        // Fallback to original algorithm if malloc fails
        for (iter = 0; iter < times_len; iter++) {
            sum += times[iter];
        }
        mean = sum / times_len;

        for (iter = 0; iter < times_len; iter++) {
            sdev += (times[iter] - mean) * (times[iter] - mean);
        }
        var = sdev / (times_len - 1);
        sd = sqrt(var);

        res->time = mean;
        res->time_sd = sd;
        return;
    }

    memcpy(sorted_times, times, times_len * sizeof(double));
    qsort(sorted_times, times_len, sizeof(double), compare_doubles);

    // Remove extreme outliers (beyond 2.5 std devs) only if we have enough samples
    if (times_len >= 10) {
        // Calculate initial stats to identify outliers
        for (iter = 0; iter < times_len; iter++) {
            sum += sorted_times[iter];
        }
        mean = sum / times_len;

        sdev = 0.0;
        for (iter = 0; iter < times_len; iter++) {
            sdev += (sorted_times[iter] - mean) * (sorted_times[iter] - mean);
        }
        sd = sqrt(sdev / (times_len - 1));

        // Remove outliers beyond 2.5 standard deviations
        double threshold = 2.5 * sd;
        valid_count = 0;
        sum = 0.0;

        for (iter = 0; iter < times_len; iter++) {
            if (fabs(sorted_times[iter] - mean) <= threshold) {
                sum += sorted_times[iter];
                valid_count++;
            }
        }

        if (valid_count < times_len / 2) {
            // Too many outliers, use all data
            valid_count = times_len;
            sum = 0.0;
            for (iter = 0; iter < times_len; iter++) {
                sum += sorted_times[iter];
            }
        }
    } else {
        // Use all data for small sample sizes
        for (iter = 0; iter < times_len; iter++) {
            sum += sorted_times[iter];
        }
    }

    mean = sum / valid_count;

    // Recalculate variance with outliers removed
    sdev = 0.0;
    uint32_t count = 0;
    double threshold = (times_len >= 10) ? 2.5 * sd : DBL_MAX;

    for (iter = 0; iter < times_len; iter++) {
        if (times_len < 10 || fabs(sorted_times[iter] - mean) <= threshold) {
            sdev += (sorted_times[iter] - mean) * (sorted_times[iter] - mean);
            count++;
        }
    }

    if (count > 1) {
        var = sdev / (count - 1);
        sd = sqrt(var);
    } else {
        sd = 0.0;
    }

    res->time = mean;
    res->time_sd = sd;
    res->samples_used = count;

    // Calculate 95% confidence interval
    if (count > 1) {
        // t-distribution critical value for 95% confidence (approximation for large samples)
        double t_critical = (count >= 30) ? 1.96 : 2.776; // Conservative estimate for small samples
        if (count >= 5 && count < 30) {
            // Rough approximation for t-distribution
            t_critical = 2.5 - 0.5 * (count - 5) / 25.0;
        }

        double margin_of_error = t_critical * (sd / sqrt(count));
        res->confidence_95_lower = mean - margin_of_error;
        res->confidence_95_upper = mean + margin_of_error;

        // Ensure confidence bounds are non-negative
        if (res->confidence_95_lower < 0) {
            res->confidence_95_lower = 0;
        }
    } else {
        res->confidence_95_lower = mean;
        res->confidence_95_upper = mean;
    }

    free(sorted_times);
}

void printResult(char * name, struct result * res)
{
    double cv = (res->time > 0) ? (res->time_sd / res->time) * 100 : 0;
    const char* stability = "";

    // Measurement stability indicators
    if (cv > 30) {
        stability = " [UNSTABLE]";
    } else if (cv > 15) {
        stability = " [NOISY]";
    } else if (cv > 5) {
        stability = " [VARIABLE]";
    }

    // Format memory information
    char memory_info[64] = "";
    if (res->memory_rss_peak_kb > 0) {
        if (res->memory_delta_kb > 0) {
            snprintf(memory_info, sizeof(memory_info), " mem: %ld kB (+%ld)",
                     res->memory_rss_peak_kb, res->memory_delta_kb);
        } else {
            snprintf(memory_info, sizeof(memory_info), " mem: %ld kB",
                     res->memory_rss_peak_kb);
        }
    }

    fprintf(stdout, "[%10s] time: %7.1f ms [%6.1f-%6.1f] (±%4.1f%%) compile: %7.2f ms%s matches: %8d (n=%d)%s"
                    " mem: %8zu B instance + %8zu B runtime\n",
            name, res->time,
            res->confidence_95_lower, res->confidence_95_upper,
            cv, res->compile_time, memory_info, res->matches, res->samples_used, stability,
            res->mem_instance, res->mem_runtime);
    fflush(stdout);
}

/*
 * Whether `res` holds a comparable measurement. An adapter which cannot compile the pattern
 * reports FAILURE_TIME_MS and 0 matches (see cppstd.cpp, boost.cpp, srell.cpp, ctre.cpp,
 * yara.c), which must not be mistaken for a valid result of 0 matches while validating: it is
 * an unsupported pattern for that engine, not an engine which disagrees with the others.
 */
static int measurement_is_valid(struct result const * res)
{
    return res->time > 0 && res->time != FAILURE_TIME_MS;
}

int validate_results(char* pattern, struct result* results, char** engine_names, int num_engines)
{
    int reference_matches = -1;
    char* reference_engine = NULL;
    int validation_errors = 0;
    int valid_engines = 0;

    // Find a reference match count from the first successful engine
    for (int i = 0; i < num_engines; i++) {
        if (measurement_is_valid(&results[i])) { // Engine succeeded
            if (reference_matches == -1) {
                reference_matches = results[i].matches;
                reference_engine = engine_names[i];
            }
            valid_engines++;
        }
    }

    // If no engines succeeded, skip validation
    if (valid_engines == 0) {
        fprintf(stderr, "WARNING: No engines succeeded for pattern '%s'\n", pattern);
        return 0;
    }

    // If only one engine succeeded, can't validate
    if (valid_engines == 1) {
        fprintf(stdout, "INFO: Only one engine (%s) succeeded for pattern '%s', skipping validation\n",
                reference_engine, pattern);
        return 0;
    }

    // Compare all successful engines against reference
    for (int i = 0; i < num_engines; i++) {
        if (measurement_is_valid(&results[i])) { // Engine succeeded
            if (results[i].matches != reference_matches) {
                fprintf(stderr, "VALIDATION ERROR: Pattern '%s' - %s found %d matches, %s found %d matches\n",
                        pattern, engine_names[i], results[i].matches,
                        reference_engine, reference_matches);
                validation_errors++;
            }
        }
    }

    if (validation_errors == 0 && valid_engines > 1) {
        // Only print success message for complex patterns to reduce noise
        if (reference_matches > 1000 || strstr(pattern, "\\p{") || strstr(pattern, "(?i)")) {
            fprintf(stdout, "VALIDATION OK: All %d engines agree on %d matches for pattern '%s'\n",
                    valid_engines, reference_matches, pattern);
        }
    }

    return validation_errors;
}

int needs_warmup(const char* engine_name)
{
    // JIT engines benefit from warmup cycles
    return (strstr(engine_name, "jit") != NULL ||
            strstr(engine_name, "re2") != NULL ||
            strstr(engine_name, "rust") != NULL);
}

long get_memory_usage_kb(const char* metric)
{
    FILE* status_file = fopen("/proc/self/status", "r");
    if (!status_file) {
        return -1;
    }

    char line[256];
    long value = -1;

    while (fgets(line, sizeof(line), status_file)) {
        if (strncmp(line, metric, strlen(metric)) == 0) {
            // Parse the value (format: "MetricName: 1234 kB")
            char* colon = strchr(line, ':');
            if (colon) {
                value = atol(colon + 1);
                break;
            }
        }
    }

    fclose(status_file);
    return value;
}

void record_memory_baseline(struct result* res)
{
    res->memory_start_kb = get_memory_usage_kb("VmRSS");
    if (res->memory_start_kb < 0) {
        res->memory_start_kb = 0;
    }
}

void record_memory_peak(struct result* res)
{
    long current_peak = get_memory_usage_kb("VmHWM");
    long current_rss = get_memory_usage_kb("VmRSS");

    if (current_peak > 0) {
        res->memory_rss_peak_kb = current_peak;
        res->memory_peak_kb = get_memory_usage_kb("VmPeak");

        if (res->memory_start_kb > 0 && current_rss > res->memory_start_kb) {
            res->memory_delta_kb = current_rss - res->memory_start_kb;
        } else {
            res->memory_delta_kb = 0;
        }
    } else {
        res->memory_rss_peak_kb = 0;
        res->memory_peak_kb = 0;
        res->memory_delta_kb = 0;
    }
}

int main(int argc, char **argv)
{
    char const * file = NULL;
    char * out_file = NULL;
    int repeat = 5;
    int c = 0;

    while ((c = getopt(argc, argv, "n:e:p:s:hvf:o:t:")) != -1) {
        switch (c) {
            case 'f':
                file = optarg;
                break;
            case 'n':
                repeat = atoi(optarg);
                break;
            case 'o':
                out_file = optarg;
                break;
            case 'e': {
                struct engines * engine = find_engine(optarg);
                if (engine == NULL) {
                    fprintf(stderr, "Unknown engine: '%s'\n", optarg);
                    print_engines(stderr);
                    exit(EXIT_FAILURE);
                }
                int iter;
                for (iter = 0; iter < selected_engine_count; iter++) {
                    if (selected_engines[iter] == engine) {
                        break;
                    }
                }
                if (iter < selected_engine_count) {
                    break; /* already selected */
                }
                if (selected_engine_count == SELECT_MAX) {
                    fprintf(stderr, "Too many -e options (max: %d).\n", SELECT_MAX);
                    exit(EXIT_FAILURE);
                }
                selected_engines[selected_engine_count++] = engine;
                break;
            }
            case 'p':
                if (add_pattern(optarg) < 0) {
                    exit(EXIT_FAILURE);
                }
                break;
            case 's': {
                struct pattern_sets * set = find_pattern_set(optarg);
                if (set == NULL) {
                    fprintf(stderr, "Unknown pattern set: '%s'\n", optarg);
                    print_pattern_sets(stderr);
                    exit(EXIT_FAILURE);
                }
                add_pattern_set(set);
                break;
            }
            case 't':
                timeout_ms = atof(optarg) * 1000.0; // Convert seconds to milliseconds
                if (timeout_ms <= 0) {
                    fprintf(stderr, "Timeout must be a positive number (in seconds)\n");
                    exit(EXIT_FAILURE);
                }
                break;
            case 'v':
                printf("%s\n", VERSION_STRING);
                exit(EXIT_SUCCESS);
            case 'h':
                printf("Usage: %s [option] -f <file> \n\n", argv[0]);
                printf("Options:\n");
                printf("  -f\tInput file.\n");
                printf("  -n\tSet number of repetitions. Default: 5\n");
                printf("  -e\tBenchmark only the specified engine. Can be repeated.\n");
                printf("  -p\tBenchmark only the specified pattern. Can be repeated.\n");
                printf("  -s\tBenchmark the specified pattern set. Can be repeated.\n");
                printf("  -o\tWrite measured data into CSV file.\n");
                printf("  -t\tSet timeout in seconds. Default: 1.0\n");
                printf("  -v\tGet the application version and build date.\n");
                printf("  -h\tPrint this help message\n\n");
                print_engines(stdout);
                print_pattern_sets(stdout);
                exit(EXIT_SUCCESS);
        }
    }

    if (file == NULL) {
        fprintf(stderr, "No input file given.\n");
        exit(EXIT_FAILURE);
    }

    if (load(file) != 0) {
        fprintf(stderr, "Failed to load file '%s'\n", file);
        exit(EXIT_FAILURE);
    }

    // Register cleanup function for proper memory management
    atexit(cleanup_data);

    /* number of enabled engines. keep at least 1 so the arrays stay valid even if
       every engine is disabled (the binary then only prints a warning). */
    enum { ENGINE_COUNT = sizeof(engines) / sizeof(engines[0]) };
    enum { RESULT_COLS = ENGINE_COUNT ? ENGINE_COUNT : 1 };
    if (ENGINE_COUNT == 0) {
        fprintf(stderr, "No regex engine is enabled.\n");
    }

    /* without -e, every registered engine is measured. without -s/-p, the default set is used */
    if (selected_engine_count == 0) {
        for (int iter = 0; iter < ENGINE_COUNT; iter++) {
            selected_engines[selected_engine_count++] = &engines[iter];
        }
    }
    if (pattern_count == 0) {
        add_pattern_set(find_pattern_set("default"));
    }

    /* the number of selected patterns is only known at runtime, so keep the table
       in the heap */
    struct result * results = calloc((size_t) pattern_count * RESULT_COLS, sizeof(struct result));
    struct result engine_results[RESULT_COLS] = {0};
    if (results == NULL) {
        fprintf(stderr, "Cannot allocate memory!\n");
        exit(EXIT_FAILURE);
    }
    int total_validation_errors = 0;

    /* the engine names of the current selection, used for validation */
    char * engine_names[RESULT_COLS] = {0};
    for (int iter = 0; iter < selected_engine_count; iter++) {
        engine_names[iter] = selected_engines[iter]->name;
    }

    for (int iter = 0; iter < pattern_count; iter++) {
        struct result * row = &results[iter * RESULT_COLS];
        find_all(patterns[iter], data, data_len, repeat, row);

        // Validate results for this pattern
        int errors = validate_results(patterns[iter], row, engine_names, selected_engine_count);
        total_validation_errors += errors;

        for (int iiter = 0; iiter < selected_engine_count; iiter++) {
            /* an engine which cannot compile the pattern reports FAILURE_TIME_MS; it did not
               measure anything, so it must not be added to the total time or memory */
            if (!measurement_is_valid(&row[iiter])) {
                continue;
            }
            engine_results[iiter].time += row[iiter].time;
            engine_results[iiter].compile_time += row[iiter].compile_time;
            engine_results[iiter].score += row[iiter].score;
            engine_results[iiter].mem_instance += row[iiter].mem_instance;
            engine_results[iiter].mem_runtime += row[iiter].mem_runtime;
        }
    }

    fprintf(stdout, "-----------------\nTotal Results:\n");
    for (int iter = 0; iter < selected_engine_count; iter++) {
        char memory_summary[64] = "";
        if (engine_results[iter].memory_rss_peak_kb > 0) {
            snprintf(memory_summary, sizeof(memory_summary), ", mem: %ld kB",
                     engine_results[iter].memory_rss_peak_kb);
        }
        fprintf(stdout, "[%10s] time:  %7.1f ms, compile: %7.2f ms, score: %6u points%s"
                        " mem: %8zu B instance + %8zu B runtime\n",
                selected_engines[iter]->name, engine_results[iter].time,
                engine_results[iter].compile_time, engine_results[iter].score, memory_summary,
                engine_results[iter].mem_instance, engine_results[iter].mem_runtime);
    }

    // Print validation and stability summary
    fprintf(stdout, "-----------------\nValidation Summary:\n");
    if (total_validation_errors == 0) {
        fprintf(stdout, "✓ ALL ENGINES PASSED VALIDATION - No discrepancies found\n");
    } else {
        fprintf(stderr, "✗ VALIDATION FAILURES: %d discrepancies found across patterns\n", total_validation_errors);
        fprintf(stderr, "WARNING: Results may not be reliable due to engine inconsistencies\n");
    }

    fprintf(stdout, "-----------------\nMeasurement Quality:\n");
    int unstable_engines = 0, noisy_engines = 0, variable_engines = 0, stable_engines = 0;

    for (int iter = 0; iter < selected_engine_count; iter++) {
        if (engine_results[iter].time > 0) {
            double cv = (engine_results[iter].time_sd / engine_results[iter].time) * 100;
            if (cv > 30) unstable_engines++;
            else if (cv > 15) noisy_engines++;
            else if (cv > 5) variable_engines++;
            else stable_engines++;
        }
    }

    fprintf(stdout, "Stable engines: %d, Variable: %d, Noisy: %d, Unstable: %d\n",
            stable_engines, variable_engines, noisy_engines, unstable_engines);

    if (unstable_engines > 0) {
        fprintf(stderr, "WARNING: %d engines show unstable measurements (>30%% CV)\n", unstable_engines);
    }

    // Memory vs Speed Analysis
    fprintf(stdout, "\n-----------------\n");
    fprintf(stdout, "Memory vs Speed Analysis:\n");

    // Calculate average memory usage and speed across all regex patterns
    double avg_memory[RESULT_COLS] = {0};
    double avg_time[RESULT_COLS] = {0};
    int valid_results[RESULT_COLS] = {0};

    for (int e = 0; e < selected_engine_count; e++) {
        for (int r = 0; r < pattern_count; r++) {
            struct result * row = &results[r * RESULT_COLS];
            if (measurement_is_valid(&row[e]) && row[e].memory_peak_kb > 0) {
                avg_memory[e] += row[e].memory_delta_kb;
                avg_time[e] += row[e].time;
                valid_results[e]++;
            }
        }
        if (valid_results[e] > 0) {
            avg_memory[e] /= valid_results[e];
            avg_time[e] /= valid_results[e];
        }
    }

    // Find most memory efficient and fastest engines
    int most_efficient = -1, fastest = -1;
    double min_memory = 1e9, min_time = 1e9;

    for (int e = 0; e < selected_engine_count; e++) {
        if (valid_results[e] > 0) {
            if (avg_memory[e] < min_memory) {
                min_memory = avg_memory[e];
                most_efficient = e;
            }
            if (avg_time[e] < min_time) {
                min_time = avg_time[e];
                fastest = e;
            }
        }
    }

    // Report memory efficiency rankings
    fprintf(stdout, "Memory Efficiency Rankings (avg delta KB):\n");
    for (int e = 0; e < selected_engine_count; e++) {
        if (valid_results[e] > 0) {
            fprintf(stdout, "  %s: %.1f kB avg\n", selected_engines[e]->name, avg_memory[e]);
        }
    }

    fprintf(stdout, "Speed Rankings (avg ms):\n");
    for (int e = 0; e < selected_engine_count; e++) {
        if (valid_results[e] > 0) {
            fprintf(stdout, "  %s: %.1f ms avg\n", selected_engines[e]->name, avg_time[e]);
        }
    }

    if (most_efficient >= 0 && fastest >= 0) {
        fprintf(stdout, "\nSummary:\n");
        fprintf(stdout, "  Most memory efficient: %s (%.1f kB avg)\n",
                selected_engines[most_efficient]->name, avg_memory[most_efficient]);
        fprintf(stdout, "  Fastest: %s (%.1f ms avg)\n",
                selected_engines[fastest]->name, avg_time[fastest]);

        if (most_efficient == fastest) {
            fprintf(stdout, "  %s wins both speed and memory efficiency!\n",
                    selected_engines[fastest]->name);
        } else {
            // Calculate memory/speed ratio for trade-off analysis
            fprintf(stdout, "  Trade-off: %s uses %.1fx more memory for %.1fx speed improvement\n",
                    selected_engines[fastest]->name,
                    avg_memory[fastest] / avg_memory[most_efficient],
                    avg_time[most_efficient] / avg_time[fastest]);
        }
    }

    if (out_file != NULL) {
        int iter, iiter;

        FILE * f;
        f = fopen(out_file, "w");
        if (!f) {
            fprintf(stderr, "Cannot open '%s'!\n", out_file);
            exit(EXIT_FAILURE);
        }

        /* write table header*/
        fprintf(f, "regex;");
        for (iter = 0; iter < selected_engine_count; iter++) {
            fprintf(f, "%s [ms];", selected_engines[iter]->name);
        }
        for (iter = 0; iter < selected_engine_count; iter++) {
            fprintf(f, "%s [compile_ms];", selected_engines[iter]->name);
        }
        for (iter = 0; iter < selected_engine_count; iter++) {
            fprintf(f, "%s [sp];", selected_engines[iter]->name);
        }
        for (iter = 0; iter < selected_engine_count; iter++) {
            fprintf(f, "%s [matches];", selected_engines[iter]->name);
        }
        for (iter = 0; iter < selected_engine_count; iter++) {
            fprintf(f, "%s [mem_inst];", selected_engines[iter]->name);
        }
        for (iter = 0; iter < selected_engine_count; iter++) {
            fprintf(f, "%s [mem_run];", selected_engines[iter]->name);
        }
        fprintf(f, "\n");

        /* write data */
        for (iter = 0; iter < pattern_count; iter++) {
            struct result * row = &results[iter * RESULT_COLS];
            fprintf(f, "%s;", patterns[iter]);

            for (iiter = 0; iiter < selected_engine_count; iiter++) {
                fprintf(f, "%7.1f;", row[iiter].time);
            }
            for (iiter = 0; iiter < selected_engine_count; iiter++) {
                fprintf(f, "%7.3f;", row[iiter].compile_time);
            }
            for (iiter = 0; iiter < selected_engine_count; iiter++) {
                fprintf(f, "%d;", row[iiter].score);
            }
            for (iiter = 0; iiter < selected_engine_count; iiter++) {
                fprintf(f, "%d;", row[iiter].matches);
            }
            for (iiter = 0; iiter < selected_engine_count; iiter++) {
                fprintf(f, "%zu;", row[iiter].mem_instance);
            }
            for (iiter = 0; iiter < selected_engine_count; iiter++) {
                fprintf(f, "%zu;", row[iiter].mem_runtime);
            }
            fprintf(f, "\n");
        }

        fclose(f);
    }

    free(results);

    /* the input buffer is released by cleanup_data(), which is registered with atexit */
    exit(EXIT_SUCCESS);
}
