#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { TypingIdle, TypingWaiting, TypingChecking, TypingCell, TypingLayer, TypingShrinking } TypingPhase;
typedef struct {
    TypingPhase phase;
    unsigned generation;
} TypingState;

static inline unsigned typing_begin(TypingState *s) {
    if (s->phase == TypingIdle) {
        s->phase = TypingWaiting;
        ++s->generation;
    }
    return s->generation;
}

static inline bool typing_move(TypingState *s, unsigned ticket, TypingPhase from, TypingPhase to) {
    if (ticket != s->generation || s->phase != from) return false;
    s->phase = to;
    return true;
}

static inline int64_t typing_duration_ns(unsigned jitter_ms) {
    return (3000LL + jitter_ms % 1500) * 1000000LL;
}
