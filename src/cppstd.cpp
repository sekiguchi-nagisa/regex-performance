#include <stdio.h>
#include <string.h>

#include "main.h"
#include "memory_tracker.h"
#include <regex>
#include <iostream>


static int search_all( std::regex& rx, const std::string& text )
{
    auto words_begin = std::sregex_iterator( text.begin(), text.end(), rx );
    auto words_end = std::sregex_iterator();
    return std::distance(words_begin, words_end);    
}

extern "C" int cppstd_find_all(char* pattern, char* subject, int subject_len, int repeat, struct result * res)
{
    TIME_TYPE start, end = 0;
    int found = 0;

    memory_tracker_init();
    const size_t mem_base = memory_tracker_live();
    try {
        TIME_TYPE compile_start, compile_end;
        GET_TIME(compile_start);
        std::regex rx(pattern,std::regex::optimize);//|std::regex::extended);
        GET_TIME(compile_end);
        res->compile_time = TIME_DIFF_IN_MS(compile_start, compile_end);
        /* the compiled regex instance. The tracker only observes the heap, so the part of the
         * instance which lives in this frame (the regex object itself) is added explicitly. */
        res->mem_instance = memory_tracker_live() - mem_base + sizeof(rx);
        std::string text( subject, subject_len );

        double * times = (double*) std::calloc(repeat, sizeof(double));
        int const times_len = repeat;
        TIME_TYPE test_start;
        GET_TIME(test_start);

        memory_tracker_reset_peak();
        const size_t mem_scan_base = memory_tracker_live();

        do {
            // Check for timeout before each iteration
            CHECK_TIMEOUT(test_start);
            GET_TIME(start);
            found = search_all( rx, text );
            GET_TIME(end);
            times[repeat - 1] = TIME_DIFF_IN_MS(start, end);

        } while (--repeat > 0);

        res->mem_runtime = memory_tracker_peak() - mem_scan_base;
        res->matches = found;
        get_mean_and_derivation(times, times_len, res);

        free(times);
    } catch ( std::exception& ex ) {
        std::cerr << "Exception thrown compiling regex [" << pattern << "]:" << ex.what() << std::endl;
        res->time = 999999;
        res->compile_time = 0;
        res->time_sd = 0;
        res->matches = 0;
        res->mem_instance = 0;
        res->mem_runtime = 0;
    }

    return 0;
}
