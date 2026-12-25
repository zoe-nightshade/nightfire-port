#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "platform/arena.h"
#include "platform/crash_report.h"
#include "platform/crt_compat.h"
#include "platform/gamepad.h"
#include "test_framework.h"
#include "test_reset.h"

namespace {

struct Options {
    const char* filter = nullptr;  // only the tests whose name contains it
    bool reverse = false;
    bool shuffle = false;
    uint32_t seed = 0;
    bool list = false;  // print the names in run order and run nothing
};

void usage(std::FILE* out) {
    std::fprintf(out, "nf_tests [filter] [--reverse | --shuffle[=SEED]] [--list]\n");
}

// 0: run; otherwise the exit code plus one.
int parse(int argc, char** argv, Options* o) {
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (std::strcmp(a, "--reverse") == 0) {
            o->reverse = true;
        } else if (std::strcmp(a, "--shuffle") == 0) {
            o->shuffle = true;
            o->seed = std::random_device{}();
        } else if (std::strncmp(a, "--shuffle=", 10) == 0) {
            char* end = nullptr;
            o->shuffle = true;
            o->seed = uint32_t(std::strtoul(a + 10, &end, 10));
            if (end == a + 10 || *end != 0) return usage(stderr), 3;
        } else if (std::strcmp(a, "--list") == 0) {
            o->list = true;
        } else if (std::strcmp(a, "--help") == 0) {
            return usage(stdout), 1;
        } else if (a[0] == '-' || o->filter != nullptr) {
            return usage(stderr), 3;
        } else {
            o->filter = a;
        }
    }
    return o->reverse && o->shuffle ? (usage(stderr), 3) : 0;
}

std::vector<const nftest::Case*> selected(const Options& o) {
    std::vector<const nftest::Case*> cases;
    for (const auto& c : nftest::registry()) {
        if (o.filter == nullptr || std::strstr(c.name, o.filter)) cases.push_back(&c);
    }
    if (o.reverse) std::reverse(cases.begin(), cases.end());
    if (o.shuffle) {
        // Not std::shuffle: its order for a seed differs between standard libraries.
        std::mt19937 rng(o.seed);
        for (size_t i = cases.size(); i > 1; --i) std::swap(cases[i - 1], cases[rng() % i]);
    }
    return cases;
}

int run_all(void* arg) {
    const Options& o = *static_cast<const Options*>(arg);
    const std::vector<const nftest::Case*> cases = selected(o);
    if (o.list) {
        for (const nftest::Case* c : cases) std::printf("%s\n", c->name);
        return 0;
    }
    if (o.shuffle) std::printf("--shuffle=%u\n", o.seed);
    int run = 0;
    // Nenhum teste lê um controle de verdade: cada um começa com uma fonte sem controles (os que simulam um põem a
    // deles). Sem isto, um controle ligado ao PC entrava nas ações dos testes (e vibrava).
    static nf::ScriptedPadSource no_pad;
    for (const nftest::Case* c : cases) {
        const int before = nftest::failures();
        no_pad = nf::ScriptedPadSource{};
        nf::set_pad_source(&no_pad);
        nftest::reset_engine_state();
        try {
            c->fn();
        } catch (const std::exception& e) {
            nftest::fail(__FILE__, __LINE__, std::string("exceção: ") + e.what());
        }
        ++run;
        std::printf("%s %s\n", nftest::failures() == before ? "ok    " : "FALHOU", c->name);
    }
    nf::set_pad_source(nullptr);
    std::printf("\n%d testes, %d falhas\n", run, nftest::failures());
    return nftest::failures() == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // sem buffer: a saída sobrevive a uma queda
    nf::install_crash_report();                // uma queda escreve a pilha (o teste que caiu é o último sem "ok")
    Options options;
    if (const int stop = parse(argc, argv, &options); stop != 0) return stop - 1;
#if NF_PTR64
    // Com NF_ARENA_INFO no ambiente (a CI do macOS e do Linux), onde ficaram a janela e a arena.
    if (nf::get_env_narrow("NF_ARENA_INFO", nullptr)) {
        const nf::arena::Stats st = nf::arena::stats();
        std::printf("arena: janela %p, reservada %p-%p (%llu MB, %llu MB depois da imagem)\n",
                    reinterpret_cast<void*>(st.window_base), reinterpret_cast<void*>(st.begin),
                    reinterpret_cast<void*>(st.end), static_cast<unsigned long long>((st.end - st.begin) >> 20),
                    static_cast<unsigned long long>((st.begin - st.window_base) >> 20));
    }
    // 64 bits: os testes rodam na pilha da arena, como o jogo (os campos do jogo guardam endereços de locais).
    return nf::arena::run_on_game_stack(run_all, &options);
#else
    return run_all(&options);
#endif
}
