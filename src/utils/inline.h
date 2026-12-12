#pragma once

/*
 * Forces inlining of tiny helpers on the hot path
 *
 * gcc doesn't always inline small helpers into large functions (eg. performMove), and which ones it
 * skips can change with unrelated edits to the caller. clang inlines them by itself.
 * Supported by both gcc and clang (MSVC is not supported by the build anyway).
 */
#define MELTDOWN_ALWAYS_INLINE [[gnu::always_inline]]
