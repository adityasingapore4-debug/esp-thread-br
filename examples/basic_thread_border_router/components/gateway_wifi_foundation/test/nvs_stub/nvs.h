#ifndef WIFI_TEST_NVS_H
#define WIFI_TEST_NVS_H
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
typedef uintptr_t nvs_handle_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;
typedef struct { size_t available_entries; } nvs_stats_t;
#define ESP_OK 0
#define ESP_ERR_NVS_NOT_FOUND 1
#define ESP_ERR_NVS_TYPE_MISMATCH 2
#define ESP_ERR_NVS_REMOVE_FAILED 3
esp_err_t nvs_open_from_partition(const char *, const char *, nvs_open_mode_t, nvs_handle_t *);
void nvs_close(nvs_handle_t);
esp_err_t nvs_get_blob(nvs_handle_t, const char *, void *, size_t *);
esp_err_t nvs_set_blob(nvs_handle_t, const char *, const void *, size_t);
esp_err_t nvs_get_stats(const char *, nvs_stats_t *);
typedef int nvs_type_t;
esp_err_t nvs_find_key(nvs_handle_t, const char *, nvs_type_t *);
esp_err_t nvs_erase_key(nvs_handle_t, const char *);
esp_err_t nvs_commit(nvs_handle_t);
#endif
