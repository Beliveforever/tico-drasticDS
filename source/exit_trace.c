#include "exit_trace.h"

#ifdef WOPLAY_EXIT_TRACE
#include <switch.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "native_game.h"

// The diagnostic uploader includes this stream alongside the previous core log.
#define TRACE_DIR "/WoPlay/Fronter/logs/nds"
#define TRACE_FILE TRACE_DIR "/drastic-exit.log.previous"
#define TRACE_LIMIT (256 * 1024)

static FsFile trace_file;
static s64 trace_offset;
static u64 trace_start;
static Handle trace_thread;
static u64 heap_base;
static u64 heap_end;
static u64 override_base;
static u64 return_image_size;
static bool trace_open;
static unsigned nvmap_free_calls;
static unsigned nvmap_free_errors;
static Result nvmap_last_error;

// Use the loader's original bounds, before WoPlay selects a usable subrange.
void *__real_envGetHeapOverrideAddr(void);
u64 __real_envGetHeapOverrideSize(void);

// libnx's nvMapClose discards the driver's result. Preserve it in the trace
// even when a renderer or the menu worker makes the call off the main thread.
Result __real_nvioctlNvmap_Free(u32 fd, u32 nvmap_handle);
Result __wrap_nvioctlNvmap_Free(u32 fd, u32 nvmap_handle) {
  const Result rc = __real_nvioctlNvmap_Free(fd, nvmap_handle);
  __atomic_add_fetch(&nvmap_free_calls, 1, __ATOMIC_RELAXED);
  if (R_FAILED(rc)) {
    __atomic_add_fetch(&nvmap_free_errors, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&nvmap_last_error, rc, __ATOMIC_RELAXED);
  }
  return rc;
}

void drastic_exit_trace(const char *format, ...) {
  if (!trace_open || threadGetCurHandle() != trace_thread ||
      trace_offset >= TRACE_LIMIT) return;
  char line[384];
  const u64 ms = armTicksToNs(armGetSystemTick() - trace_start) / 1000000;
  const int prefix = snprintf(line, sizeof(line), "[+%llu ms] ", (unsigned long long)ms);
  if (prefix < 0 || (size_t)prefix >= sizeof(line) - 1) return;
  va_list args;
  va_start(args, format);
  const int count = vsnprintf(line + prefix, sizeof(line) - prefix, format, args);
  va_end(args);
  if (count < 0) return;
  size_t size = (size_t)prefix + count;
  if (size > sizeof(line) - 1) size = sizeof(line) - 1;
  line[size++] = '\n';
  const Result rc = fsFileWrite(&trace_file, trace_offset, line, size, FsWriteOption_Flush);
  if (R_SUCCEEDED(rc)) trace_offset += size;
  else svcOutputDebugString(line, size);
}

void drastic_exit_trace_begin(void) {
  FsFileSystem sd;
  const Result open_sd = fsOpenSdCardFileSystem(&sd);
  if (R_FAILED(open_sd)) {
    woplay_core_log(4, "exit.trace", "Could not open SD card for exit tracing");
    return;
  }
  fsFsCreateDirectory(&sd, "/WoPlay/Fronter");
  fsFsCreateDirectory(&sd, "/WoPlay/Fronter/logs");
  fsFsCreateDirectory(&sd, TRACE_DIR);
  fsFsCreateFile(&sd, TRACE_FILE, 0, 0);
  FsFile file;
  Result rc = fsFsOpenFile(&sd, TRACE_FILE, FsOpenMode_Write | FsOpenMode_Append, &file);
  if (R_SUCCEEDED(rc)) {
    rc = fsFileGetSize(&file, &trace_offset);
    if (R_SUCCEEDED(rc) && trace_offset >= TRACE_LIMIT - 16384) {
      rc = fsFileSetSize(&file, 0);
      trace_offset = 0;
    }
    // Keep an independent handle alive while libnx closes its original FS session.
    if (R_SUCCEEDED(rc)) rc = serviceClone(&file.s, &trace_file.s);
    if (R_FAILED(rc)) fsFileClose(&file);
  }
  fsFsClose(&sd);
  if (R_FAILED(rc)) {
    woplay_core_log(4, "exit.trace", "Could not open or clone the exit trace file");
    return;
  }
  trace_thread = threadGetCurHandle();
  trace_start = armGetSystemTick();
  trace_open = true;

  const char *program = wo_return_program();
  FILE *f = *program ? fopen(program, "rb") : NULL;
  if (f) {
    NroHeader header;
    if (fseek(f, sizeof(NroStart), SEEK_SET) == 0 &&
        fread(&header, sizeof(header), 1, f) == 1 && header.magic == NROHEADER_MAGIC)
      return_image_size = ((u64)header.size + header.bss_size + 4095) & ~4095ULL;
    fclose(f);
  }
  drastic_exit_trace("=== DraStic %s, Unix time %lld ===", WOPLAY_EXIT_TRACE_VERSION,
                     (long long)time(NULL));
  drastic_exit_trace("return target=%s image+ bss=%llu, session argument=%s",
                     program, (unsigned long long)return_image_size,
                     strstr(wo_return_arguments(), " --woplay-return ") ? "present" : "absent");

  const Result heap_query = svcGetInfo(&heap_base, InfoType_HeapRegionAddress,
                                      CUR_PROCESS_HANDLE, 0);
  override_base = (uintptr_t)__real_envGetHeapOverrideAddr();
  const u64 override_size = __real_envGetHeapOverrideSize();
  if (R_SUCCEEDED(heap_query) && heap_base && override_base >= heap_base &&
      override_size && override_size <= UINT64_MAX - override_base) {
    heap_end = override_base + override_size;
    drastic_exit_trace("loader heap: size=0x%llx override offset=0x%llx size=0x%llx",
                       (unsigned long long)(heap_end - heap_base),
                       (unsigned long long)(override_base - heap_base),
                       (unsigned long long)override_size);
  } else {
    drastic_exit_trace("loader heap bounds unavailable (heap query rc=0x%08x)",
                       (unsigned)heap_query);
  }
}

static void trace_heap_range(const char *stage, const char *range, u64 begin, u64 end) {
  if (begin >= end) return;
  unsigned ranges = 0;
  u64 device_bytes = 0, ipc_bytes = 0, uncached_bytes = 0, borrowed_bytes = 0;
  u64 other_bytes = 0;
  for (u64 pos = begin; pos < end;) {
    MemoryInfo info;
    u32 page;
    const Result query = svcQueryMemory(&info, &page, pos);
    if (R_FAILED(query) || info.addr + info.size <= pos) {
      drastic_exit_trace("%s %s query rc=0x%08x offset=0x%llx", stage, range,
                         (unsigned)query, (unsigned long long)(pos - heap_base));
      return;
    }
    const u64 block_end = info.addr + info.size;
    const u64 next = block_end < end ? block_end : end;
    const u64 bytes = next - pos;
    const bool device = info.device_refcount || (info.attr & MemAttr_IsDeviceMapped);
    const bool ipc = info.ipc_refcount || (info.attr & MemAttr_IsIpcMapped);
    const bool uncached = info.attr & MemAttr_IsUncached;
    const bool borrowed = info.attr & MemAttr_IsBorrowed;
    if (device) device_bytes += bytes;
    if (ipc) ipc_bytes += bytes;
    if (uncached) uncached_bytes += bytes;
    if (borrowed) borrowed_bytes += bytes;
    if (info.type != MemType_Heap || info.perm != Perm_Rw ||
        (info.attr & ~(MemAttr_IsDeviceMapped | MemAttr_IsIpcMapped |
                       MemAttr_IsUncached | MemAttr_IsBorrowed)))
      other_bytes += bytes;
    if (device || ipc || uncached) {
      if (++ranges <= 8)
        drastic_exit_trace("%s %s offset=0x%llx size=0x%llx type=0x%x perm=0x%x attr=0x%x device=%u ipc=%u",
                           stage, range, (unsigned long long)(pos - heap_base),
                           (unsigned long long)bytes, info.type, info.perm, info.attr,
                           info.device_refcount, info.ipc_refcount);
    }
    pos = next;
  }
  drastic_exit_trace("%s %s mapped/uncached ranges=%u device=%llu ipc=%llu uncached=%llu borrowed=%llu other=%llu bytes",
                     stage, range, ranges, (unsigned long long)device_bytes,
                     (unsigned long long)ipc_bytes, (unsigned long long)uncached_bytes,
                     (unsigned long long)borrowed_bytes, (unsigned long long)other_bytes);
}

void drastic_exit_trace_heap(const char *stage) {
  if (!trace_open) return;
  drastic_exit_trace("%s nvmap free calls=%u failures=%u last_rc=0x%08x", stage,
                     __atomic_load_n(&nvmap_free_calls, __ATOMIC_RELAXED),
                     __atomic_load_n(&nvmap_free_errors, __ATOMIC_RELAXED),
                     (unsigned)__atomic_load_n(&nvmap_last_error, __ATOMIC_RELAXED));
  if (!heap_end) return;
  const u64 image_end = return_image_size < heap_end - heap_base
      ? heap_base + return_image_size : heap_end;
  trace_heap_range(stage, "return image", heap_base, image_end);
  trace_heap_range(stage, "beyond return image", image_end, heap_end);
}

#define TRACE_LIBNX_EXIT(name) \
  void __real_##name(void); \
  void __wrap_##name(void) { \
    drastic_exit_trace("libnx " #name " begin"); \
    __real_##name(); \
    drastic_exit_trace("libnx " #name " complete"); \
  }

TRACE_LIBNX_EXIT(fsExit)
TRACE_LIBNX_EXIT(__nx_win_exit)
TRACE_LIBNX_EXIT(timeExit)
TRACE_LIBNX_EXIT(hidExit)
TRACE_LIBNX_EXIT(appletExit)
TRACE_LIBNX_EXIT(smExit)

Result __real_fsdevUnmountAll(void);
Result __wrap_fsdevUnmountAll(void) {
  drastic_exit_trace("libnx fsdevUnmountAll begin");
  const Result rc = __real_fsdevUnmountAll();
  drastic_exit_trace("libnx fsdevUnmountAll complete rc=0x%08x", (unsigned)rc);
  return rc;
}

void NX_NORETURN __real___nx_exit(int result, LoaderReturnFn loader);
void NX_NORETURN __wrap___nx_exit(int result, LoaderReturnFn loader) {
  drastic_exit_trace_heap("before loader jump");
  drastic_exit_trace("jumping to loader callback=%s result=0x%08x",
                     loader ? "present" : "absent", (unsigned)result);
  if (trace_open) {
    // Drop only the clone handle, without closing the shared domain object twice.
    svcCloseHandle(trace_file.s.session);
    trace_open = false;
  }
  __real___nx_exit(result, loader);
}
#endif
