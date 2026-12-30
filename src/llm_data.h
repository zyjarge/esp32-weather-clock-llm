#ifndef ESP32_UI_LLM_DATA_H
#define ESP32_UI_LLM_DATA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LLM_MAX_PROVIDERS 6
#define LLM_MAX_WINDOWS   6

typedef struct {
    char id[12];
    float used;
    float limit;
    float pct;
    float reset;
} llm_window_t;

typedef struct {
    char id[16];
    char name[24];
    uint8_t enabled;
    uint8_t status;
    float age;
    char tier[24];
    uint8_t sub_status;
    float price;
    float renew;
    uint8_t auto_renew;
    uint8_t nwin;
    llm_window_t win[LLM_MAX_WINDOWS];
} llm_provider_t;

typedef struct {
    uint8_t valid;
    uint8_t nprov;
    uint32_t server_ts;
    float age;
    uint32_t fetched_ms;
    char error[40];
    llm_provider_t prov[LLM_MAX_PROVIDERS];
} llm_snapshot_t;

void llm_data_init(void);
void llm_data_refresh(void);
void llm_data_copy(llm_snapshot_t *out);

#ifdef __cplusplus
}
#endif

#endif
