#include "wifi_store_nvs.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned opens, closes, writes, commits;
static esp_err_t open_error, read_error, write_error, commit_error;
static size_t blob_size=28, available=100;
#ifdef WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION
static uint8_t read_blob[WIFI_STORE_RECORD_MAX];
#endif
static nvs_open_mode_t mode;
static bool reset_fixture, slots[2];
static unsigned erases;
static esp_err_t erase_error;
static bool legacy_namespace, legacy_slots[2], unrelated_key = true;
static esp_err_t legacy_error;
static esp_err_t legacy_read_error;

esp_err_t nvs_erase_key(nvs_handle_t h, const char *key)
{
    assert(reset_fixture && h == 1 && mode == NVS_READWRITE);
    if (legacy_namespace) {
        assert(!strcmp(key, "ssid") || !strcmp(key, "password"));
        unsigned slot = !strcmp(key, "password");
        erases++;
        if (legacy_error && slot == 1) return legacy_error;
        if (!legacy_slots[slot]) return ESP_ERR_NVS_NOT_FOUND;
        legacy_slots[slot] = false;
        return ESP_OK;
    }
    assert(!strcmp(key, "slot_a") || !strcmp(key, "slot_b"));
    unsigned slot = !strcmp(key, "slot_b");
    erases++;
    if (erase_error && slot == 1) return erase_error;
    if (!slots[slot]) return ESP_ERR_NVS_NOT_FOUND;
    slots[slot] = false;
    return ESP_OK;
}

esp_err_t nvs_open_from_partition(const char *p, const char *ns, nvs_open_mode_t m, nvs_handle_t *h)
{
    assert(!strcmp(p,"nvs"));
    legacy_namespace = !strcmp(ns,"wifi_config");
    assert(legacy_namespace || !strcmp(ns,"gw_wifi"));
    opens++; mode=m; *h=1; return open_error;
}
esp_err_t nvs_find_key(nvs_handle_t h, const char *key, nvs_type_t *type)
{
    assert(reset_fixture && h == 1 && type && mode == NVS_READONLY);
    if (legacy_namespace) {
        assert(!strcmp(key, "ssid") || !strcmp(key, "password"));
        if (legacy_read_error) return legacy_read_error;
        *type = 0;
        return legacy_slots[!strcmp(key, "password")] ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
    }
    assert(!strcmp(key, "slot_a") || !strcmp(key, "slot_b"));
    if (read_error) return read_error;
    *type = 0;
    return slots[!strcmp(key, "slot_b")] ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
void nvs_close(nvs_handle_t h) { assert(h==1); closes++; }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *p, size_t *n)
{
    assert(h==1 && (!strcmp(key,"slot_a") || !strcmp(key,"slot_b")));
    if(read_error) return read_error;
    if(p) { assert(*n>=blob_size);
#ifdef WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION
        memcpy(p,read_blob,blob_size);
#else
        memset(p,0,blob_size);
#endif
    }
    *n=blob_size; return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *p, size_t n)
{
    assert(h==1 && mode==NVS_READWRITE && p && n==28 && !strcmp(key,"slot_a"));
    writes++; return write_error;
}
esp_err_t nvs_get_stats(const char *p, nvs_stats_t *s)
{
    assert(!strcmp(p,"nvs")); s->available_entries=available; return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { assert(h==1); commits++; return commit_error; }
int main(int argc, char **argv)
{
    wifi_nvs_adapter_t a; wifi_store_io_t io=wifi_nvs_boundary(&a);
    if (argc > 1 && !strncmp(argv[1], "reset-", 6)) {
        reset_fixture = true;
        slots[0] = slots[1] = strcmp(argv[1], "reset-empty") != 0;
        legacy_slots[0] = legacy_slots[1] = true;
        if (!strcmp(argv[1], "reset-erase")) erase_error = ESP_ERR_NVS_REMOVE_FAILED;
        if (!strcmp(argv[1], "reset-commit")) commit_error = 99;
        if (!strcmp(argv[1], "reset-readback")) read_error = ESP_ERR_NVS_TYPE_MISMATCH;
        bool success = !strcmp(argv[1], "reset-empty") || !strcmp(argv[1], "reset-populated");
        assert(wifi_nvs_reset_cleanup(&a) == success);
        assert(erases == 2 && !io.reopen(io.ctx));
        if (success) {
            assert(!slots[0] && !slots[1]);
            assert(wifi_nvs_reset_cleanup(&a));
            assert(wifi_nvs_reset_legacy_cli_cleanup(&a));
            assert(!legacy_slots[0] && !legacy_slots[1] && unrelated_key);
            assert(wifi_nvs_reset_legacy_cli_cleanup(&a));
        } else {
            assert(!wifi_nvs_reset_cleanup(&a) && erases == 2);
        }
        puts("PASS Wi-Fi slot cleanup and terminal storage fence");
        return 0;
    }
    if (argc > 1 && !strncmp(argv[1], "legacy-", 7)) {
        reset_fixture = true;
        legacy_slots[0] = legacy_slots[1] = strcmp(argv[1], "legacy-empty") != 0;
        assert(wifi_nvs_reset_cleanup(&a));
        erases = 0;
        if (!strcmp(argv[1], "legacy-erase")) legacy_error = ESP_ERR_NVS_REMOVE_FAILED;
        if (!strcmp(argv[1], "legacy-commit")) commit_error = 99;
        if (!strcmp(argv[1], "legacy-readback")) legacy_read_error = ESP_ERR_NVS_TYPE_MISMATCH;
        bool success = !strcmp(argv[1], "legacy-populated") ||
                       !strcmp(argv[1], "legacy-empty");
        assert(wifi_nvs_reset_legacy_cli_cleanup(&a) == success);
        assert(erases == 2 && unrelated_key && !io.reopen(io.ctx));
        if (!success) assert(!wifi_nvs_reset_legacy_cli_cleanup(&a));
        puts("PASS legacy CLI key retirement");
        return 0;
    }
    uint8_t bytes[WIFI_STORE_RECORD_MAX]={0}; size_t n=0;
    assert(!opens && io.reopen(io.ctx)); assert(mode==NVS_READONLY);
    assert(io.read(io.ctx,0,bytes,sizeof(bytes),&n)==WIFI_IO_OK && n==28);
    blob_size=112; assert(io.read(io.ctx,0,bytes,sizeof(bytes),&n)==WIFI_IO_INVALID && !n);
    blob_size=28; read_error=ESP_ERR_NVS_TYPE_MISMATCH;
    assert(io.read(io.ctx,1,bytes,sizeof(bytes),&n)==WIFI_IO_INVALID);
    read_error=ESP_ERR_NVS_NOT_FOUND;
    assert(io.read(io.ctx,1,bytes,sizeof(bytes),&n)==WIFI_IO_MISSING);
    read_error=99; assert(io.read(io.ctx,1,bytes,sizeof(bytes),&n)==WIFI_IO_ERROR);
    read_error=0;
#if defined(WIFI_NVS_ISOLATED_SYNTHETIC_TEST) || defined(WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION) || defined(WIFI_NVS_REAL_DEVELOPMENT_PERSISTENCE)
#ifdef WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION
    assert(!io.write(io.ctx,0,bytes,28) && !writes);
    wifi_config_t fixture={.mode=1,.ssid_len=4,.secret_len=8};
    memcpy(fixture.ssid,"TEST",4); memcpy(fixture.secret,"syntheti",8);
    assert(wifi_record_encode(&fixture,1,bytes,sizeof(bytes),&n) && n==28);
    memcpy(fixture.ssid,"REAL",4);
    assert(wifi_record_encode(&fixture,1,bytes,sizeof(bytes),&n));
    assert(!io.write(io.ctx,0,bytes,n) && !writes);
    memcpy(read_blob,bytes,n);
    assert(io.read(io.ctx,0,bytes,sizeof(bytes),&n)==WIFI_IO_ERROR && !n);
    memset(read_blob,0,sizeof(read_blob));
    memcpy(fixture.ssid,"TEST",4); memcpy(fixture.secret,"synthetj",8);
    assert(wifi_record_encode(&fixture,1,bytes,sizeof(bytes),&n));
    assert(!io.write(io.ctx,0,bytes,n) && !writes);
    memcpy(fixture.secret,"syntheti",8);
    assert(wifi_record_encode(&fixture,1,bytes,sizeof(bytes),&n));
    wifi_zero(&fixture,sizeof(fixture));
#endif
    available=0; assert(!io.write(io.ctx,0,bytes,28) && !writes);
    wifi_nvs_adapter_t existing;
    wifi_store_io_t other=wifi_nvs_boundary(&existing); assert(other.reopen(other.ctx));
    available=100; assert(io.write(io.ctx,0,bytes,28)); assert(io.commit(io.ctx));
    assert(writes==1 && commits==1 && mode==NVS_READWRITE);
    if(argc>1 && !strcmp(argv[1],"commit")) {
        commit_error=99; assert(!io.commit(io.ctx));
    } else {
        write_error=ESP_ERR_NVS_REMOVE_FAILED; assert(!io.write(io.ctx,0,bytes,28));
    }
    assert(a.uncertain && wifi_nvs_restart_required(&a) && !io.reopen(io.ctx));
    assert(wifi_nvs_restart_required(&existing) && !other.reopen(other.ctx));
    /* A fresh object in the same process is not subsystem recovery. Separate
     * test processes exercise write/commit failures from a genuine fresh RAM
     * lifetime; neither this constructor nor close may clear uncertainty. */
    write_error=commit_error=0; io=wifi_nvs_boundary(&a);
    assert(a.uncertain && !io.reopen(io.ctx));
    unsigned before=writes; assert(!io.write(io.ctx,0,bytes,28) && writes==before);
    assert(!io.commit(io.ctx));
    assert(io.read(io.ctx,0,bytes,sizeof(bytes),&n)==WIFI_IO_ERROR);
    puts("HOST_MOCK_VALIDATION: enabled NVS adapter and process-lifetime uncertainty latch PASS");
#else
    (void)argc; (void)argv;
    assert(!io.write(io.ctx,0,bytes,28)); assert(!io.commit(io.ctx));
    assert(!writes && !commits && mode==NVS_READONLY);
    puts("HOST_MOCK_VALIDATION: default NVS write lock PASS");
#endif
    wifi_nvs_close(&a); assert(closes>0);
    open_error=ESP_ERR_NVS_NOT_FOUND; assert(io.reopen(io.ctx)==!a.uncertain);
    return 0;
}
