#pragma once
#include <atomic>
#include <functional>
#include <stdexcept>
#include <string>

namespace pipo {

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Cancelled : Error {
    Cancelled() : Error("Operacion cancelada") {}
};

// Se llama desde el hilo que procesa, con valores 0..1.
using ProgressFn = std::function<void(double)>;

struct Job {
    ProgressFn progress;
    const std::atomic<bool>* cancel = nullptr;

    void check() const {
        if (cancel && cancel->load()) throw Cancelled();
    }
    void report(double p) const {
        check();
        if (progress) progress(p);
    }
    // Sub-tarea que ocupa el tramo [from, to] del progreso total.
    Job slice(double from, double to) const {
        Job j;
        j.cancel = cancel;
        if (progress) j.progress = [f = progress, from, to](double p) { f(from + (to - from) * p); };
        return j;
    }
};

} // namespace pipo
