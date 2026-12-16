#include "drastic_config.h"
#include <assert.h>
#include <stdlib.h>

static void check_layout(DrasticRuntimeConfig *config, int width, int height) {
  const DrasticLayoutMode mode = config->layout;
  const int pip = mode == DRASTIC_LAYOUT_PIP_TOP || mode == DRASTIC_LAYOUT_PIP_BOTTOM;
  const int triple = mode == DRASTIC_LAYOUT_HYBRID_TOP || mode == DRASTIC_LAYOUT_HYBRID_BOTTOM;
  const int bottom = mode == DRASTIC_LAYOUT_HYBRID_BOTTOM ||
      mode == DRASTIC_LAYOUT_PRIORITY_BOTTOM || mode == DRASTIC_LAYOUT_PIP_BOTTOM;
  drastic_config_calculate_layout(config, width, height);
  assert(config->screen_count == (triple ? 3 : 2));
  const DrasticScreenRect *main = config->screens, *small = main + 1;
  assert(main->screen == (bottom ^ config->swap_screens));
  assert(main->width > small->width && main->height > small->height);
  assert(small->blocks_touch == pip);
  if (pip) {
    assert(small->x > main->x && small->y > main->y);
    assert(small->x + small->width < main->x + main->width);
    assert(small->y + small->height < main->y + main->height);
  } else {
    assert(small->x >= main->x + main->width - 0.01f);
  }
  if (triple) {
    assert(small->screen == config->swap_screens);
    assert(small[1].screen != small->screen);
  } else {
    assert(main->screen != small->screen);
  }
  for (int i = 0; i < config->screen_count; ++i) {
    const DrasticScreenRect *rect = &config->screens[i];
    assert(rect->x >= 0 && rect->y >= 0);
    assert(rect->x + rect->width <= width + 0.01f);
    assert(rect->y + rect->height <= height + 0.01f);
    int x, y;
    const bool hit = drastic_config_map_touch(config, rect->x + rect->width / 2,
        rect->y + rect->height / 2, &x, &y);
    assert(hit == (rect->screen == 1));
    if (hit) assert(abs(x - 128) <= 1 && abs(y - 96) <= 1);
  }
}

int main(void) {
  DrasticRuntimeConfig config = {0};
  assert(drastic_layout_from_key("hybrid_top") == DRASTIC_LAYOUT_HYBRID_TOP);
  assert(drastic_layout_from_key("hybrid_bottom") == DRASTIC_LAYOUT_HYBRID_BOTTOM);
  assert(drastic_layout_from_key("unknown") == DRASTIC_LAYOUT_HORIZONTAL);
  for (int i = 0; i < DRASTIC_LAYOUT_COUNT; ++i)
    assert(drastic_layout_from_key(drastic_layout_key((DrasticLayoutMode)i)) == (DrasticLayoutMode)i);
  config.screen_gap = 8;
  const DrasticLayoutMode modes[] = {
      DRASTIC_LAYOUT_PIP_TOP, DRASTIC_LAYOUT_PIP_BOTTOM,
      DRASTIC_LAYOUT_PRIORITY_TOP, DRASTIC_LAYOUT_PRIORITY_BOTTOM,
      DRASTIC_LAYOUT_HYBRID_TOP, DRASTIC_LAYOUT_HYBRID_BOTTOM};
  for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
    config.layout = modes[i];
    for (config.rotation = 0; config.rotation < 4; ++config.rotation)
      for (config.swap_screens = 0; config.swap_screens <= 1; ++config.swap_screens)
        for (config.integer_scale = 0; config.integer_scale <= 1; ++config.integer_scale) {
          check_layout(&config, 1280, 720);
          check_layout(&config, 1920, 1080);
        }
  }
}
