// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// For objects that take long to free (a word list of half a million words: a third of a second) and are shared by the
// threads that answer keys: whoever lets go of one last hands it to a thread of the system's pool.
#ifndef CXXIME_FREED_ASIDE_H_
#define CXXIME_FREED_ASIDE_H_

#include <memory>

#include <windows.h>

namespace cxxime {

template <typename T>
std::shared_ptr<T> freed_aside(std::unique_ptr<T> object) {
    return std::shared_ptr<T>(object.release(), [](T* unused) {
        const auto free = [](void* it) -> DWORD {
            delete static_cast<T*>(it);
            return 0;
        };
        if (!QueueUserWorkItem(free, unused, WT_EXECUTELONGFUNCTION)) delete unused;
    });
}

}  // namespace cxxime

#endif  // CXXIME_FREED_ASIDE_H_
