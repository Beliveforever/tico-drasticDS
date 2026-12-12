#pragma once

#ifdef WOPLAY_EXIT_TRACE
void drastic_exit_trace_begin(void);
void drastic_exit_trace(const char *format, ...) __attribute__((format(printf, 1, 2)));
void drastic_exit_trace_heap(const char *stage);
#else
#define drastic_exit_trace_begin() ((void)0)
#define drastic_exit_trace(...) ((void)0)
#define drastic_exit_trace_heap(stage) ((void)0)
#endif
