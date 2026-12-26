#pragma once
#include "ui_actions.h"
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* `index` also asks for the folder's letter index. */
esp_err_t panel_commands_media_browse(const char *media_content_type,
                                      const char *media_content_id, size_t offset, bool index);
esp_err_t panel_commands_media_play(const char *media_content_type,
                                    const char *media_content_id);
esp_err_t panel_commands_handle(ui_action_t action, void *context);
#ifdef __cplusplus
}
#endif
