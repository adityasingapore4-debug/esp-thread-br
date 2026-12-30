#include "wifi_store_nvs.h"
#include <string.h>

static const char *const keys[2]={"slot_a","slot_b"};
/* One serialized storage worker. This latch belongs to the NVS lifetime, not
 * an adapter object. Do not clear it on handle close or adapter replacement. */
static bool subsystem_uncertain;
/* Cleanup is terminal for normal adapter operations in this boot. */
static bool subsystem_reset_fenced;
#if defined(WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION) && \
    (!defined(UN_ADR091_PHYSICAL_BLE_QUALIFICATION) || defined(WIFI_NVS_ISOLATED_SYNTHETIC_TEST))
#error "Disposable hardware NVS requires the physical BLE qualification profile"
#endif
#if defined(WIFI_NVS_REAL_DEVELOPMENT_PERSISTENCE) && \
    (!defined(UN_ADR091_PHYSICAL_BLE_QUALIFICATION) || \
     defined(WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION) || defined(WIFI_NVS_ISOLATED_SYNTHETIC_TEST))
#error "Real development persistence requires its own physical profile"
#endif
#if defined(WIFI_NVS_ISOLATED_SYNTHETIC_TEST) || defined(WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION) || defined(WIFI_NVS_REAL_DEVELOPMENT_PERSISTENCE)
static const bool writes_enabled=true;
#else
static const bool writes_enabled=false;
#endif
#ifdef WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION
/* Fail closed on every persistent write: this profile cannot persist customer
 * credentials even if an upstream qualification guard is accidentally relaxed. */
static bool disposable_record(const uint8_t *bytes, size_t n)
{
    wifi_config_t config={0}; uint32_t generation=0;
    bool ok=wifi_record_decode(bytes,n,&config,&generation) && generation &&
        config.mode==1u && config.ssid_len==4u && config.secret_len==8u &&
        !memcmp(config.ssid,"TEST",4u) &&
        !memcmp(config.secret,"syntheti",8u);
    wifi_zero(&config,sizeof(config));
    return ok;
}
#endif

void wifi_nvs_close(wifi_nvs_adapter_t *a)
{
    if(a->opened) nvs_close(a->handle);
    a->handle=0; a->opened=false; a->writable=false;
}
static bool reopen(void *ctx)
{
    wifi_nvs_adapter_t *a=ctx;
    wifi_nvs_close(a);
    /* REMOVE_FAILED can require NVS reinitialization, not just handle reopen.
     * This component cannot deinitialize shared NVS safely. Keep UNKNOWN until
     * an external controlled real restart reinitializes the partition. */
    if(wifi_nvs_restart_required(a)) return false;
    esp_err_t err=nvs_open_from_partition(WIFI_STORE_PARTITION,WIFI_STORE_NAMESPACE,
                                        NVS_READONLY,&a->handle);
    if(err==ESP_ERR_NVS_NOT_FOUND) return true;
    a->opened=err==ESP_OK;
    return a->opened;
}
static wifi_io_result_t read_slot(void *ctx, unsigned slot, uint8_t *p, size_t cap, size_t *n)
{
    wifi_nvs_adapter_t *a=ctx;
    *n=0;
    if(wifi_nvs_restart_required(a)) return WIFI_IO_ERROR;
    if(slot>1 || cap>WIFI_STORE_RECORD_MAX) return WIFI_IO_ERROR;
    if(!a->opened) return WIFI_IO_MISSING;
    size_t size=0;
    esp_err_t err=nvs_get_blob(a->handle,keys[slot],NULL,&size);
    if(err==ESP_ERR_NVS_NOT_FOUND) return WIFI_IO_MISSING;
    if(err==ESP_ERR_NVS_TYPE_MISMATCH) return WIFI_IO_INVALID;
    if(err!=ESP_OK) return WIFI_IO_ERROR;
    if(size>cap || size<16) return WIFI_IO_INVALID;
    err=nvs_get_blob(a->handle,keys[slot],p,&size);
    if(err!=ESP_OK) return WIFI_IO_ERROR;
#ifdef WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION
    /* Never adopt an existing valid record containing non-fixture credentials.
     * Corrupt records still go to the normal two-slot corruption handling. */
    wifi_config_t decoded={0}; uint32_t generation=0;
    bool valid=wifi_record_decode(p,size,&decoded,&generation);
    wifi_zero(&decoded,sizeof(decoded));
    if(valid && !disposable_record(p,size)) {
        wifi_zero(p,size);
        return WIFI_IO_ERROR;
    }
#endif
    *n=size; return WIFI_IO_OK;
}
static bool write_slot(void *ctx, unsigned slot, const uint8_t *p, size_t n)
{
    wifi_nvs_adapter_t *a=ctx;
    if(!writes_enabled || wifi_nvs_restart_required(a) || slot>1 || n<16 || n>WIFI_STORE_RECORD_MAX) return false;
#ifdef WIFI_NVS_DISPOSABLE_HARDWARE_QUALIFICATION
    if(!disposable_record(p,n)) return false;
#endif
    /* Best-effort capacity guard; shared users may allocate after this check.
     * nvs_set_blob errors remain UNKNOWN, including REMOVE_FAILED. */
    nvs_stats_t stats={0};
    if(nvs_get_stats(WIFI_STORE_PARTITION,&stats)!=ESP_OK ||
       stats.available_entries<3u+(n+31u)/32u) return false;
    if(!a->writable) {
        wifi_nvs_close(a);
        if(nvs_open_from_partition(WIFI_STORE_PARTITION,WIFI_STORE_NAMESPACE,
                                  NVS_READWRITE,&a->handle)!=ESP_OK) return false;
        a->opened=true; a->writable=true;
    }
    bool ok=nvs_set_blob(a->handle,keys[slot],p,n)==ESP_OK;
    if(!ok) a->uncertain=subsystem_uncertain=true;
    return ok;
}
static bool commit(void *ctx)
{
    wifi_nvs_adapter_t *a=ctx;
    if(!writes_enabled || wifi_nvs_restart_required(a) || !a->opened || !a->writable) return false;
    bool ok=nvs_commit(a->handle)==ESP_OK;
    if(!ok) a->uncertain=subsystem_uncertain=true;
    return ok;
}
wifi_store_io_t wifi_nvs_boundary(wifi_nvs_adapter_t *a)
{
    /* Fresh adapter only. No NVS API is called until the owner initializes. */
    memset(a,0,sizeof(*a));
    a->uncertain=subsystem_uncertain;
    wifi_store_io_t io={a,read_slot,write_slot,commit,reopen}; return io;
}
bool wifi_nvs_restart_required(void *ctx)
{
    const wifi_nvs_adapter_t *a=ctx;
    return subsystem_reset_fenced || subsystem_uncertain || a->uncertain;
}


/* Called by the serialized storage owner after draining its worker. Use a
 * fresh handle because absence must also be established for corrupt blobs
 * and keys of the wrong type. Never read credential bytes for verification. */
bool wifi_nvs_reset_cleanup(wifi_nvs_adapter_t *adapter)
{
    if (!adapter) return false;
    subsystem_reset_fenced = true;
    wifi_nvs_close(adapter);
    if (subsystem_uncertain) return false;

    nvs_handle_t handle;
    esp_err_t err = nvs_open_from_partition(WIFI_STORE_PARTITION,
        WIFI_STORE_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return true;
    if (err != ESP_OK) goto uncertain;
    nvs_close(handle);

    if (nvs_open_from_partition(WIFI_STORE_PARTITION, WIFI_STORE_NAMESPACE,
                                NVS_READWRITE, &handle) != ESP_OK) goto uncertain;
    bool erased = true;
    for (unsigned i = 0; i < 2; ++i) {
        err = nvs_erase_key(handle, keys[i]);
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
            erased = false;
            break;
        }
    }
    if (erased) erased = nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (!erased) goto uncertain;

    err = nvs_open_from_partition(WIFI_STORE_PARTITION, WIFI_STORE_NAMESPACE,
                                  NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return true;
    if (err != ESP_OK) goto uncertain;
    bool absent = true;
    for (unsigned i = 0; i < 2; ++i) {
        nvs_type_t type;
        if (nvs_find_key(handle, keys[i], &type) != ESP_ERR_NVS_NOT_FOUND)
            absent = false;
    }
    nvs_close(handle);
    if (absent) return true;

uncertain:
    adapter->uncertain = subsystem_uncertain = true;
    return false;
}

bool wifi_nvs_reset_legacy_cli_cleanup(wifi_nvs_adapter_t *adapter)
{
    if (!adapter || !subsystem_reset_fenced || subsystem_uncertain) return false;
    static const char *const legacy_keys[2] = {"ssid", "password"};
    nvs_handle_t handle;
    esp_err_t err = nvs_open_from_partition(WIFI_STORE_PARTITION,
                                              "wifi_config", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return true;
    if (err != ESP_OK) goto uncertain;
    nvs_close(handle);

    err = nvs_open_from_partition(WIFI_STORE_PARTITION,
                                  "wifi_config", NVS_READWRITE, &handle);
    if (err != ESP_OK) goto uncertain;
    bool erased = true;
    for (unsigned i = 0; i < 2; ++i) {
        err = nvs_erase_key(handle, legacy_keys[i]);
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
            erased = false;
            break;
        }
    }
    if (erased) erased = nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (!erased) goto uncertain;

    err = nvs_open_from_partition(WIFI_STORE_PARTITION,
                                  "wifi_config", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return true;
    if (err != ESP_OK) goto uncertain;
    bool absent = true;
    for (unsigned i = 0; i < 2; ++i) {
        nvs_type_t type;
        if (nvs_find_key(handle, legacy_keys[i], &type) != ESP_ERR_NVS_NOT_FOUND)
            absent = false;
    }
    nvs_close(handle);
    if (absent) return true;

uncertain:
    adapter->uncertain = subsystem_uncertain = true;
    return false;
}
