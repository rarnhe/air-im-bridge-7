#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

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

typedef enum {
    TypingIgnoreUnrelated, TypingIgnoreEcho, TypingIgnoreStatus, TypingPeerMessage
} TypingEvent;

// IMChat also delivers local echoes, status changes and typing events through
// _handleIncomingMessage:. Only positive evidence of peer content ends a run.
static inline TypingEvent typing_classify(bool sameChat, bool ownItem, bool sameGuid,
                                         bool directionKnown, bool fromMe, bool typing,
                                         bool hasContent) {
    if (!sameChat) return TypingIgnoreUnrelated;
    if (ownItem || sameGuid || fromMe) return TypingIgnoreEcho;
    if (!directionKnown || typing || !hasContent) return TypingIgnoreStatus;
    return TypingPeerMessage;
}

static inline bool typing_same_chat(bool identical, const char *a, const char *b) {
    return identical || (a && b && *a && strcmp(a, b) == 0);
}
