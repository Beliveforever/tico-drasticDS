#include "drastic_frame.h"

#include <stdint.h>

#include "core_patch.h"
#include "drastic_gpu3d.h"

/* r2.6.0.4a build 109. */
enum {
  /* Once per frame: reads the buttons, waits while the game is paused, and
   * saves, loads and resets when it was asked to. */
  POLL_INPUT = 0x16e74,
  POLL_INPUT_CALL = 0x8087c,
  SAVE_STATE = 0x17308,
  AUTOSAVE_CALL = 0x1709c,
};

static void (*g_poll_input)(uint8_t *input);
static int (*g_save_state)(uint32_t slot);
static uint32_t g_autosave; /* 1 + the slot */

static int autosave(uint32_t slot) {
  g_autosave = slot + 1;
  return 0;
}

static void frame(uint8_t *input) {
  g_poll_input(input);
  if (g_autosave && drastic_gpu3d_picture_complete()) {
    const uint32_t slot = g_autosave - 1;
    g_autosave = 0;
    g_save_state(slot);
  }
}

bool drastic_frame_install(so_module *module) {
  (void)module;
  if (!core_patch_call(POLL_INPUT_CALL, POLL_INPUT, (void *)frame) ||
      !core_patch_call(AUTOSAVE_CALL, SAVE_STATE, (void *)autosave))
    return false;
  g_poll_input = (void (*)(uint8_t *))core_patch_address(POLL_INPUT);
  g_save_state = (int (*)(uint32_t))core_patch_address(SAVE_STATE);
  return true;
}
