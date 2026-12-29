/* Offline regression tests for the arXiv screens and metadata worker. */
#undef NDEBUG
#include <assert.h>
#define main arxiv_main
#define FETCH "./worker"
#include "../ui/arxiv.c"
#undef main

int main(void) {
    char id[64];
    assert(!normalise("  arXiv:1706.03762v2 ", id, sizeof id) && !strcmp(id, "1706.03762v2"));
    assert(!normalise("https://arxiv.org/pdf/hep-th/9901001.pdf", id, sizeof id) && !strcmp(id, "hep-th/9901001"));
    assert(!normalise("https://arxiv.org/abs/2001.1234#page=3", id, sizeof id) && !strcmp(id, "2001.1234"));
    assert(normalise("solar wind", id, sizeof id));
    assert(normalise("1706.03762 more terms", id, sizeof id));
    assert(normalise("../../1706.03762", id, sizeof id));

    show(TRENDING, "");
    for (int i = 0; i < 200 && !finished(); i++) usleep(10000);
    assert(!failed && !worker && stale && total() == 2);
    assert(!strcmp(results[1].id, "hep-th/9901001"));
    assert(!strcmp(summaries[0], "First abstract") && !strcmp(summaries[1], "Second abstract"));
    saved[0] = results[1];
    nsaved = 1;
    assert(find_saved(results[1].id) == 0);
    show(SEARCH, "solar wind");
    assert(worker > 0);
    show(SAVED, "");
    assert(!worker && !batch && total() == 1 && !top);
    show(SUBJECTS, "");
    assert(total() == NSUBJECTS);
    puts("PASS arXiv lookups, results, cache status and cancellation");
    return 0;
}
