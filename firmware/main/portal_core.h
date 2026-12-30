#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "crypto_vault.h"

typedef bool (*portal_save_cb_t)(void);
typedef void (*portal_clock_cb_t)(uint64_t utc_epoch);

typedef struct {
    bool active;
    bool authed;
    bool dirty;
    bool staging;
    char pin[8];
    uint32_t rem_sec;
} portal_core_info_t;

typedef struct {
    bool stage;
    int idx;
    int type;
    int alg;
    int digits;
    int period;
    bool fav;
    char title[ENTRY_TITLE_MAX];
    char user[ENTRY_USER_MAX];
    char pass[ENTRY_PASS_MAX];
    char raw_totp[164];
    char note[ENTRY_NOTE_MAX];
} portal_entry_req_t;

/* Shared @LINK:<title> helpers reused by UI & portal core. */
int  portal_find_linked_totp_idx(const vault_data_t *v, const char *acct_title);
void portal_set_note_link(char *note, size_t cap, const char *acct_title);
void portal_strip_ctrl(char *s, bool keep_nl);

/* Transport-agnostic PIN-protected vault session core (runs strictly on the 16 KB main task). */
bool portal_core_start(vault_data_t *vault,
                       portal_save_cb_t on_save,
                       portal_clock_cb_t on_clock);
void portal_core_stop(void);
/* Returns true if session expired or locked out and caller should exit portal. */
bool portal_core_tick(void);

/* Returns 0=ok, 403=wrong pin, 423=locked out (5 fails). */
int  portal_core_auth(const char *pin, char out_tok[33]);
bool portal_core_check_tok(const char *tok);
bool portal_core_take_dirty(void);
void portal_core_get_info(portal_core_info_t *out);

uint16_t portal_core_count(void);
bool portal_core_format_item_json(uint16_t idx, char *out, size_t cap);

/* All mutating calls require valid tok and return static status/error token strings. */
const char *portal_core_entry(const char *tok, const portal_entry_req_t *req, bool *out_ok);
const char *portal_core_commit(const char *tok, bool *out_ok);
const char *portal_core_discard(const char *tok, bool *out_ok);
const char *portal_core_del(const char *tok, int idx, bool *out_ok);
const char *portal_core_time(const char *tok, uint64_t utc, bool *out_ok);
