// The touch screen player's remembered settings (volume, filter, last folder), kept in NVS so they
// survive a power-off. The UI saves only a few seconds after the last change, so dragging the volume
// slider makes one write, not dozens (a flash write briefly stalls both cores).
#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "touch28.h"

#define NS "player"

void settings_load(settings *s)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    nvs_handle_t h;
    if (err != ESP_OK || nvs_open(NS, NVS_READONLY, &h) != ESP_OK)
        return; // first boot: keep the defaults
    uint8_t v;
    if (nvs_get_u8(h, "vol", &v) == ESP_OK && v <= 100)
        s->volume = v;
    if (nvs_get_u8(h, "filter", &v) == ESP_OK && v < 3)
        s->filter = v;
    size_t len = sizeof s->folder;
    char folder[sizeof s->folder];
    if (nvs_get_str(h, "folder", folder, &len) == ESP_OK)
        strcpy(s->folder, folder);
    nvs_close(h);
    printf("Settings: volume %d, filter %d, folder %s\n", s->volume, s->filter, s->folder);
}

void settings_save(const settings *s)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK)
        return;
    nvs_set_u8(h, "vol", s->volume);
    nvs_set_u8(h, "filter", s->filter);
    nvs_set_str(h, "folder", s->folder);
    nvs_commit(h);
    nvs_close(h);
}
