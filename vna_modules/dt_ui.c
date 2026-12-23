/*
 * Dude Tested full-screen interface (portrait, ports on top).
 *
 * Included at the end of ui.c so it can use the button and touch helpers.
 * Screens are drawn by dt_screens.c from a dt_model_t that this file fills
 * from the live firmware state. On the H4 this is the whole interface: the
 * NanoVNA-D Classic screens are not built (see dt_plot.c).
 *
 * GPL v3 or later, same as NanoVNA-D.
 */
#ifdef __DT_UI__
#include "dt_screens.h"
#include "dt_cjk.h"
#ifndef DT_BANDS_ALL
#define DT_BANDS_ALL DT_BAND_COUNT   // a build without the custom range (the ports define only DT_BAND_COUNT)
#endif

void lcd_set_rotation(uint8_t r);
void lcd_set_flip(bool flip);
#define DT_ROT_PORTRAIT      3     // MADCTL MX: ports on top (H4 turned a quarter turn clockwise)
#define DT_ROT_PORTRAIT_ALT  1     // the other portrait orientation, selectable in Settings

// Settings kept in the config's spare bytes, so the config layout does not change
#define DT_CFG_THEME     config._reserved[0]
#define DT_CFG_FLAGS     config._reserved[1]
#define DT_CFG_BAND      config._reserved[2]   // bits 0-4: last band used + 1 (0 = none). Bits 5-6: custom VF. Bit 7: ITU
#define DT_FLAG_ROT_ALT  0x01
#define DT_FLAG_JOG_REV  0x02
#define DT_FLAG_ITU0     0x04      // ITU region bit 0 (was Classic Mode; ignored legacy bit reused)
#define DT_FLAG_IMPORTED 0x08      // stock-layout calibrations already looked for
#define DT_FLAG_METRES   0x20      // Cable Check in metres (default feet)
#define DT_FLAG_VF_CUSTOM 0x40     // Cable Check uses a typed velocity factor, not a coax in the list
#define DT_FLAG_VF_B4    0x80      // custom VF hundredths, bit 4
// Custom velocity factor is 0.00-0.99 (two digits). The config has no spare byte, so the
// hundredths are split across bits that the other settings do not use:
//   bits 0-3  theme high nibble (that nibble is the coax index when custom is off)
//   bit 4     DT_FLAG_VF_B4
//   bit 5     DT_CFG_BAND bit 0x20
//   bit 6     DT_CFG_BAND bit 0x40
// ITU region: FLAGS bit 0x04 + BAND bit 0x80, see dt_itu_load()
#define DT_BAND_MASK     0x1F
#define DT_BAND_VF_MASK  0x60
#define DT_BAND_ITU1     0x80
#define DT_BAND_NUM      (DT_CFG_BAND & DT_BAND_MASK)
#define DT_SET_BAND(n)   (DT_CFG_BAND = (uint8_t)((DT_CFG_BAND & ~DT_BAND_MASK) | ((n) & DT_BAND_MASK)))
#define DT_FLAG_CLASSIC  DT_FLAG_ITU0   // old name kept for the sim's legacy-flag test
// Theme byte: low nibble theme, high nibble Cable Check coax type
#define DT_THEME_IDX     ((DT_CFG_THEME & 0x0F) % DT_THEME_COUNT)
#define DT_COAX_IDX      ((DT_CFG_THEME >> 4) % DT_COAX_COUNT)

enum { V_MENU, V_CHECK, V_MULTI, V_GROUPS, V_BANDS, V_CAL_SETUP, V_CAL_STEP, V_CAL_DONE, V_SETTINGS, V_ABOUT, V_SAVED, V_TUNE, V_KEYPAD, V_CHART, V_CABLE, V_HELP, V_CABLE_TBL, V_COAXT, V_ADV,
       V_CUSTOM,     // V_CUSTOM: BANDS > Custom range (only with DT_CUSTOM_RANGE)
       V_FILTER, V_CHOKE,   // Filter Check and Choke Check on PORT 2 (only with DT_S21)
       V_PC };       // V_PC: a program on the computer is using the unit (the F V2 USB console)

// Main menu entries
// Cable Check coax types: velocity factor (typical; foam and solid versions differ)
static const struct { const char *name; float vf; } dt_coax[] = {
  {"RG-58", 0.66f}, {"RG-8X", 0.78f}, {"RG-213", 0.66f}, {"LMR-240", 0.84f},
  {"LMR-400", 0.85f}, {"RG-174", 0.66f}, {"RG-316", 0.69f}, {"RG-6", 0.85f}, {"RG-59", 0.66f},
};
#define DT_COAX_COUNT ((int)(sizeof dt_coax / sizeof dt_coax[0]))
#define DT_VF_MIN 30                 // custom velocity factor: 0.30 or more (real coax is about 0.60-0.95)
static int dt_vf_on(void) { return (DT_CFG_FLAGS & DT_FLAG_VF_CUSTOM) != 0; }
static int dt_vf_hh(void) {          // 0-99, only meaningful while dt_vf_on()
  int v = (DT_CFG_THEME >> 4) & 0x0F;
  if (DT_CFG_FLAGS & DT_FLAG_VF_B4) v |= 0x10;
  if (DT_CFG_BAND & 0x20) v |= 0x20;
  if (DT_CFG_BAND & 0x40) v |= 0x40;
  return v > 99 ? 99 : v;
}
static char *dt_cat(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }

// Cable Check loss table: one frequency per band
static const struct { const char *name; freq_t f; } dt_loss_tbl[] = {
  {"160m", 1850000}, {"80m", 3650000}, {"40m", 7150000}, {"20m", 14175000}, {"15m", 21225000},
  {"10m", 28500000}, {"6m", 50300000}, {"2m", 146000000}, {"1.25m", 223500000}, {"70cm", 440000000},
  {"LoRa 868", 868000000}, {"LoRa 915", 915000000},
};
#define DT_LOSS_TBL ((int)(sizeof dt_loss_tbl / sizeof dt_loss_tbl[0]))
#define DT_C_MPS      299792458.0f

// The main menu holds what a first-time user needs. Charts and tests that go deeper sit one
// level down, under Advanced, so new ones never crowd the first screen.
enum { M_CHECK, M_MULTI, M_TUNE, M_SWR, M_CABLE, M_SAVED, M_CAL, M_ADV, M_SETTINGS, M_COUNT };
#ifdef DT_S21
enum { A_SMITH, A_RX, A_COAXT, A_LOSS, A_FILTER, A_CHOKE, A_COUNT };   // the last three measure through PORT 2
_Static_assert(DTM_FILT_NOSIG == DT_FILT_NOSIG && DTM_FILT_NOTCH == DT_FILT_NOTCH, "dt_screens.h has the filter types of nanovna.h");
#else
enum { A_SMITH, A_RX, A_COAXT, A_COUNT };   // the SWR Chart is on the main menu: an SWR curve is a beginner's view too
#endif
#ifdef DT_V2
#define DT_VERSION "DT-1.17"      // the DipStick these ports were last brought up to; they show their own version
#else
#define DT_VERSION "DT-2.0"       // shown on the H4's About screen (keep main.c's "info" text in step)
#endif
#define DT_FV2_VERSION "V2.0-test6"    // the NanoVNA-F V2 Rev.D: DipStick 2.0 (the same number is in NANOVNA_F_V2/Makefile)
#if defined(DT_FV2)
#ifdef DT_FV3                     // NanoVNA-F V3: its own version number (the same number is in NANOVNA_F_V2/Makefile)
#undef DT_FV2_VERSION
#define DT_FV2_VERSION "V2.0-test2"
#ifdef DT_CJK
#define DT_FV2_NAME "NanoVNA-F V3 中文版 "
#else
#define DT_FV2_NAME "NanoVNA-F V3 port "
#endif
#elif defined(DT_F1)              // original NanoVNA-F: its own version number (the same number is in NANOVNA_F/Makefile)
#undef DT_FV2_VERSION
#define DT_FV2_VERSION "V0.2"
#define DT_FV2_NAME "NanoVNA-F port "
#elif defined(DT_FV2_REVC)        // Rev.C: no room for the PORT 2 screens, so it keeps its own number
#undef DT_FV2_VERSION
#define DT_FV2_VERSION "V0.19-test1"
#define DT_FV2_NAME "NanoVNA-F V2 Rev.C "
#else
#define DT_FV2_NAME "NanoVNA-F V2 port "
#endif
// About line with the screen ID added, filled in by the port at start-up (dt_fv2_set_lcd). The ID
// is what tells the F V2's different LCD panels apart, so it is the first thing to ask for in a report.
static char dt_fv2_about[56];
// callsign.txt from the update drive, for the main menu: read once at start-up (NANOVNA_F_V2/callsign.c).
// Longer files are ignored, as the stock firmware does.
#define DT_OWNER_MAX 50
static char dt_owner[DT_OWNER_MAX + 1];   // "" = none
static void dt_fv2_set_lcd(const uint8_t id[3]) {
  static const char base[] = DT_FV2_VERSION " \x80 LCD ", hex[] = "0123456789ABCDEF";
  char *q = dt_fv2_about;
  for (const char *b = DT_FV2_NAME; *b;) *q++ = *b++;
  for (const char *b = base; *b;) *q++ = *b++;
  for (int k = 0; k < 3; k++) { *q++ = hex[id[k] >> 4]; *q++ = hex[id[k] & 15]; }
  *q = 0;
}
#endif
// Settings entries
#if defined(DT_FV2) && !defined(DT_FV3) && !defined(DT_F1)
#define DT_FV2_DIMMER   // F V2 Rev.C and Rev.D: brightness and Screen (#166). Not yet the F V3 or the original NanoVNA-F
#endif
#if defined(DT_FV2_DIMMER)
// NanoVNA-F V2: no SD card, no H4 generator chip, firmware goes in through its own
// U-disk bootloader. Entries past S_COUNT are never listed (their code stays as is);
// they reuse S_COUNT's number on, so every index stays inside M.items[].
enum { S_THEME, S_BRIGHT, S_SCREEN, S_JOG, S_TOUCH, S_REF, S_ITU, S_ABOUT, S_COUNT, S_GEN = S_COUNT, S_BACKUP, S_RESTORE, S_DFU };
#elif defined(DT_FV2)
// NanoVNA-F V3 and the original NanoVNA-F: no SD card, no H4 generator chip, firmware goes in through its own
// U-disk bootloader, and the screen has one way up. Entries past S_COUNT are never
// listed (their code stays as is); they reuse S_COUNT's number on, so every index
// stays inside M.items[].
enum { S_THEME, S_JOG, S_TOUCH, S_REF, S_ITU, S_ABOUT, S_COUNT, S_BRIGHT = S_COUNT, S_SCREEN, S_GEN, S_BACKUP, S_RESTORE, S_DFU };
#elif defined(DT_V2)
// V2_2: no dimmable backlight, no SD card, no H4 generator chip: those entries
// sit past S_COUNT, so they are never listed (their code stays as is). They
// start at S_COUNT's own number so the last one stays inside M.items[].
enum { S_THEME, S_SCREEN, S_JOG, S_TOUCH, S_REF, S_ITU, S_DFU, S_ABOUT, S_COUNT, S_BRIGHT = S_COUNT, S_GEN, S_BACKUP, S_RESTORE };
#else
enum { S_THEME, S_BRIGHT, S_SCREEN, S_JOG, S_TOUCH, S_REF, S_ITU, S_GEN, S_BACKUP, S_RESTORE, S_DFU, S_ABOUT, S_COUNT };
#endif

// ITU region code: FLAGS 0x04 = bit 0, BAND 0x80 = bit 1.
//   0 = Region 2 (virgin), 1 = Region 2 (0x04 alone is the old Classic Mode flag,
//   so units upgraded from DT-0.4/0.5 stay on Region 2), 2 = Region 1, 3 = Region 3
static int dt_itu_load(void) {
  int c = ((DT_CFG_FLAGS & DT_FLAG_ITU0) ? 1 : 0) | ((DT_CFG_BAND & DT_BAND_ITU1) ? 2 : 0);
  return c == 2 ? DT_ITU_R1 : c == 3 ? DT_ITU_R3 : DT_ITU_R2;
}
static void dt_itu_store(int r) {
  DT_CFG_FLAGS &= (uint8_t)~DT_FLAG_ITU0;
  DT_CFG_BAND &= (uint8_t)~DT_BAND_ITU1;
  if (r == DT_ITU_R1) DT_CFG_BAND |= DT_BAND_ITU1;
  else if (r == DT_ITU_R3) { DT_CFG_BAND |= DT_BAND_ITU1; DT_CFG_FLAGS |= DT_FLAG_ITU0; }
}

typedef struct { const char *name, *span; freq_t lo, hi; uint8_t slot; } dt_calrange_t;
static const dt_calrange_t dt_cal_ranges[] = {
  {CN("HF ALL", "HF 全段"),    "1.5\x83" "31 MHz",    1500000,   31000000, 0},
  {"VHF/UHF",   "45\x83" "475 MHz",   45000000,  475000000, 1},
  {"LoRa/33cm", "800\x83" "1000 MHz", 800000000, 1000000000, 2},
#ifdef DT_V2
#ifdef DT_F1
  {"1-1.3 GHz", "1\x83" "1.3 GHz",     1000000000U, 1300000000U, 3},   // original NanoVNA-F: 23cm and ADS-B 1090
#else
  {"1-3 GHz",   "1\x83" "3 GHz",       1000000000U, 3000000000U, 3},   // 23cm, ADS-B, 2.4 GHz
#endif
#ifdef DT_CAL_EVERYTHING
  // A port with room for a sixth slot (the F V2 Rev.D): the rough calibration over 1.5 to 1000 MHz, as on
  // the H4. Slots 0 to 4 stay where they were, so calibrations made before are still good.
  // On a unit that goes to 3 GHz it is not "everything": it is named for what it covers, from 1 MHz, and
  // the 1 to 3 GHz range beside it covers the rest (asked for on the first Rev.D that ran it).
  {"1MHz-1GHz", "1\x83" "1000 MHz", 1000000, 1000000000, 5},
#endif
};
#ifdef DT_CAL_EVERYTHING
#define DT_CAL_PRESETS 5
#define DT_CAL_WIDE    4                       // the accurate ranges, HF ALL to 1-3 GHz
#define DT_CAL_SEL_BAND DT_CAL_PRESETS         // the This band only row in Calibrate
#define DT_CAL_EXACT(range) ((range) >= DT_CAL_WIDE)
#define DT_CAL_BAND_SLOT 4                     // "This band only" keeps its slot; Everything has slot 5
_Static_assert(SAVEAREA_MAX == 6, "Everything on a port needs a sixth slot");
#else
#define DT_CAL_PRESETS 4
#define DT_CAL_BAND_SLOT (SAVEAREA_MAX - 1)   // "This band only" (5 slots on the SAA-2N)
#endif
#elif defined(DT_CAL_EVERYTHING)
  // DT-2.0: one rough calibration for the whole of 1.5 to 1000 MHz. dt_find_cal_slot() takes the narrowest
  // calibration that covers a range, so this one is used only where none of the others reaches:
  // between HF and VHF/UHF, between VHF/UHF and LoRa, and for any custom range. 201 points over
  // 1 GHz are 5 MHz apart (HF ALL: 0.15 MHz), which is why the accurate ranges are not stretched
  // to meet instead. It has slot 3, which is a band's slot until this is calibrated.
  {CN("EVERYTHING", "全部"), "1.5\x83" "1000 MHz", 1500000, 1000000000, 3},
};
#define DT_CAL_PRESETS 4
#define DT_CAL_WIDE    3                       // the accurate ranges, HF ALL to LoRa/33cm
#define DT_CAL_SEL_BAND DT_CAL_PRESETS         // the This band only row in Calibrate
#define DT_CAL_EXACT(range) ((range) >= DT_CAL_WIDE)   // Everything, like This band only, replaces whatever its slot holds
#else
};
#define DT_CAL_PRESETS 3
#endif
#ifndef DT_CAL_WIDE
#define DT_CAL_WIDE    DT_CAL_PRESETS          // every preset is an accurate range
#define DT_CAL_SEL_BAND 3
#define DT_CAL_EXACT(range) ((range) == DT_CAL_PRESETS)
#endif

static const struct { const char *name, *span; uint8_t first, count; } dt_groups[] = {
  {"HF",             "160m\x83" "10m",   DT_BAND_HF_FIRST,   DT_BAND_VU_FIRST - DT_BAND_HF_FIRST},
  {"VHF / UHF",      "6m\x83" "23cm",    DT_BAND_VU_FIRST,   DT_BAND_LORA_FIRST - DT_BAND_VU_FIRST},
  {"LoRa / ISM",     "433 \x80 868 \x80 915", DT_BAND_LORA_FIRST, DT_BAND_SVC_FIRST - DT_BAND_LORA_FIRST},
  {CN("Other services", "其他业务"), CN("Air \x80 Marine \x80 GMRS \x80 CB", "航空 \x80 海事 \x80 GMRS \x80 CB"), DT_BAND_SVC_FIRST, DT_BAND_COUNT - DT_BAND_SVC_FIRST},
};
#define DT_GROUPS 4

#ifdef DT_CJK
// Band names in dt_bands[] are measurement data and stay as they are; the UI
// shows Chinese labels for the English service names and the custom range.
static const char *dt_band_label(int b) {
  const char *n = dt_bands[b].name;
  if (!strcmp(n, "Airband")) return "航空";
  if (!strcmp(n, "Marine")) return "海事";
  if (!strcmp(n, "Custom")) return "自定义";
  return n;
}
static const char *dt_mode_label(int mode) {
  const char *n = dt_mode_name(mode);
  if (!strcmp(n, "BAND")) return "波段";
  if (!strcmp(n, "DIGITAL")) return "数字";
  return n;
}
static const char *dt_itu_label(int region) {
  const char *n = dt_itu_name(region);
  if (!strcmp(n, "Region 1")) return "区域 1";
  if (!strcmp(n, "Region 2")) return "区域 2";
  if (!strcmp(n, "Region 3")) return "区域 3";
  return n;
}
#else
#define dt_band_label(b) (dt_bands[b].name)
#define dt_mode_label(mode) dt_mode_name(mode)
#define dt_itu_label(region) dt_itu_name(region)
#endif

#if defined(DT_S21)
#define DT_MULTI_MAX 12                         // and Choke Check's twelve rows, 160m to 2m
#else
#define DT_MULTI_MAX 10
#endif
static struct {
  bool active, dirty, have;
  uint8_t view, sel, group;
  uint8_t cal_range;               // 0..2 presets, 3 = this band only
  uint8_t cal_step, cal_done, cal_warn, cal_busy, cal_save_bad;
  dt_result_t res;
  // multi-band scan
  uint8_t multi_group, multi_busy, multi_n;
  uint8_t multi_state[DT_MULTI_MAX];   // 0 not scanned, 1 measured, 2 no calibration, 3 scanning
  float   multi_swr[DT_MULTI_MAX];
  freq_t  multi_f[DT_MULTI_MAX];
  // saved results
  uint16_t cmp_seq;                    // saved result drawn in Antenna Check, 0 = none
  uint8_t del_armed;                   // DELETE pressed once, press again to delete
  uint8_t sd_armed;                    // Restore pressed once, press again to restore
  uint8_t cal_armed;                   // This band only would replace a calibration another band uses: START again
                                       // (2: a whole range named the older calibrations inside it, which it replaces)
#ifdef DT_CAL_MANAGE
  uint8_t cal_inner;                   // those calibrations' slots, one bit each: cleared when the new one is saved
#endif
  const char *sd_msg;                  // result of the last SD backup / restore
  uint8_t band_save;                   // band changed with the arrows, not saved yet
  uint8_t chart, mk, mk_set;           // chart type, marker sample, marker placed by the user
  uint8_t chart_adv;                   // the chart was opened from Advanced: back returns there, not to the main menu
  uint8_t help_from, help_sel;         // the screen a help page was opened from
  uint8_t dfu_armed;
  uint8_t about_taps;                  // taps on the About screen (easter egg at 5)                   // Settings > Firmware update pressed once
  // cable check
  uint8_t cab_busy, cab_nocal, cab_pick, cab_pick_sel;   // cab_pick: coax selector box is up
  // coax test: step 0 length, 1 open, 2 short, 3 results
  uint8_t cx_step, cx_lstep, cx_err, cx_busy;
  int16_t cx_len10;                    // real length in tenths of a foot or metre, 0 = not given
  float cx_z0;
  dt_cable_t cx;
  uint8_t vf_edit, vf_n, vf_d0, vf_d1, vf_key, vf_err;  // custom velocity factor: 0.XX
  dt_cable_t cab;
  float cab_loss_hf, cab_loss_vhf, cab_loss_band;
  float cab_tbl[DT_LOSS_TBL];          // loss per dt_loss_tbl entry, < 0 = not measured
  int8_t cab_band;                     // band whose loss is in cab_loss_band, -1 none
  systime_t band_time;                 // when it changed
  // tune mode
  freq_t tune_f;
  uint8_t tune_step, tune_have;
  int8_t tune_cal;                     // calibration slot covering tune_f, -1 none
  float tune_swr, tune_r, tune_x, tune_best;
  // frequency keypad (Tune Mode, and Antenna Check's TARGET)
  char kp[DT_KP_LEN + 1];
  uint8_t kp_target;                   // the keypad was opened from Antenna Check, to type the TARGET (issue #68);
                                       // 2 and 3: from Custom range, for its start and its end
  const char *kp_err;
#ifdef DT_CUSTOM_RANGE
  // Custom range as it is being typed (BANDS > Custom range). "Use this range" checks it and
  // makes it the custom range (dt_custom_lo/hi); until then the one in use is untouched.
  freq_t cu_lo, cu_hi;                 // 0 = not typed yet
  uint8_t cu_err;                      // why "Use this range" said no (the notes in V_CUSTOM), 0 = it did not
#endif
#ifdef DT_CAL_MANAGE
  uint8_t clr_armed;                   // Calibrate: CLEAR pressed once on the highlighted row, press again to remove it
#endif
#ifdef DT_S21
  // PORT 2 screens. (Choke Check keeps its rows in the multi-band scan's arrays: multi_state
  // (1 measured), multi_swr for the dB and multi_f for the ohms.)
  int8_t thru_slot;                    // the calibration the THRU step is added to
  uint8_t thru_ret;                    // the PORT 2 screen that asked for the THRU step (0: the calibration steps did)
  uint8_t s21_wide;                    // Loss / Gain shows the wide sweep
  uint8_t s21_need;                    // as M.s21_need, for the screen that is open
  uint8_t fl_state, fl_busy;           // Filter Check: 0 not measured, 1 measured
#ifdef DT_CHOKE_JIG
  uint8_t ck_step;                     // Choke Check reading its leads: 0 no, 1 join the leads, 2 part them
  uint8_t ck_jig;                      // bit g: group g's leads measured joined
  uint8_t ck_done;                     // both lead readings taken since Choke Check was opened
  uint8_t ck_err;                      // the step just tried: 1 the leads did not read as joined, 2 not as parted
  uint16_t ck_jbad;                    // rows where the lead readings found the leads not fit to measure with
  uint16_t ck_bad;                     // rows that warn: those, and the ones where the last MEASURE read R below zero
#endif
  uint8_t fl_inside;
  freq_t fl_bl, fl_bh;                 // the band it was measured for
  dt_filter_t fl;
  float fl_loss, fl_blk[3];
#endif
} U;
#ifdef DT_CJK
static char dt_cal_warn[160];
static char dt_cal_name[24];
static char dt_multi_txt[DT_MULTI_MAX][32];
#else
static char dt_cal_warn[64];                       // what dt_cal_start() found ("Replaces what " + band + " and others use. START again.")
static char dt_cal_name[12];
static char dt_multi_txt[DT_MULTI_MAX][20];
#endif

static const freq_t dt_tune_steps[] = {100, 1000, 10000, 100000, 1000000};
#define DT_TUNE_STEPS (int)(sizeof dt_tune_steps / sizeof dt_tune_steps[0])

static dt_model_t M;
#ifdef DT_CAL_MANAGE
static int dt_cal_row_slot(int i);
#endif
#ifdef DT_S21
static int dt_s21_cal(int thru);
static uint8_t dt_s21_need(void);
// Choke Check lists the HF bands, 160m to 10m, then 6m and 2m, which come straight after 10m
// in dt_bands. Each group is swept on its own calibration: HF ALL, and VHF/UHF.
#define DT_CHOKE_FIRST DT_BAND_HF_FIRST
#define DT_CHOKE_HF    (DT_BAND_VU_FIRST - DT_BAND_HF_FIRST)
#define DT_CHOKE_N     (DT_CHOKE_HF + 2)
#endif

bool dt_ui_active(void) { return U.active; }

//------------------------------------------------------------------------------
// Helpers
//------------------------------------------------------------------------------
static int8_t dt_battery_pct(void) {
  int v = adc_vbat_read();
  if (v <= 0) return -1;
  int p = (v - 3200) * 100 / (4100 - 3200);
  return p < 0 ? 0 : p > 100 ? 100 : p;
}

static bool dt_cal_ok(void) { return (cal_status & CALSTAT_APPLY) != 0; }
// For the status bar: 1 calibrated, 2 a built-in starter (approximate), 0 none
static int dt_cal_state(void) { return !dt_cal_ok() ? 0 : current_props._reserved == DT_CAL_STARTER ? 2 : 1; }
// The same for a saved slot (-1: none)
static int dt_slot_state(int slot) {
  const properties_t *p = slot >= 0 ? get_properties(slot) : NULL;
  return !p || !(p->_cal_status & CALSTAT_APPLY) ? 0 : p->_reserved == DT_CAL_STARTER ? 2 : 1;
}
// Any calibration made on this unit (not a built-in starter)?
static bool dt_own_cal(void) {
  for (int id = 0; id < SAVEAREA_MAX; id++) {
    const properties_t *p = get_properties(id);
    if (p && (p->_cal_status & CALSTAT_APPLY) && p->_reserved != DT_CAL_STARTER) return true;
  }
  return false;
}

// Name for a saved slot: preset name if it is one of ours, else "SLOT n". One buffer per slot:
// the band list keeps the pointer for every row, so a shared one showed every row the last slot.
static const char *dt_slot_name(int slot) {
#ifdef DT_CJK
  static char name[SAVEAREA_MAX][16];
#else
  static char name[SAVEAREA_MAX][8];
#endif
  if (slot < 0 || slot >= SAVEAREA_MAX) return NULL;
  char *buf = name[slot];
  { const properties_t *p = get_properties(slot);
    if (p && p->_reserved == DT_CAL_STARTER) return CN("STARTER", "起始"); }
  for (int i = 0; i < DT_CAL_PRESETS; i++)
    if (dt_cal_ranges[i].slot == slot) {
      const properties_t *p = get_properties(slot);
      if (p && p->_cal_frequency0 == dt_cal_ranges[i].lo && p->_cal_frequency1 == dt_cal_ranges[i].hi)
        return dt_cal_ranges[i].name;
    }
  const properties_t *p = get_properties(slot);
  if (p && p->_reserved == DT_CAL_IMPORTED) return CN("IMPORTED", "导入");
  if (p && p->_reserved == DT_CAL_FROM_SD) return CN("FROM SD", "源自 SD");
  const char *pre = CN("SLOT ", "槽位 ");
  size_t n = strlen(pre);
  memcpy(buf, pre, n);
  dt_fmt_uint(buf + n, slot);
  return buf;
}

static void dt_view_range(int b, freq_t *lo, freq_t *hi) {
  freq_t m = (dt_band_hi(b) - dt_band_lo(b)) / 2;
#ifdef DT_CUSTOM_RANGE
  if (b == DT_BAND_CUSTOM) m = 0;                  // swept, and calibrated, exactly as typed
#endif
  *lo = dt_band_lo(b) - m;
  *hi = dt_band_hi(b) + m;
}

#ifndef DT_V2
// The calibration's name beside band b (or the custom range): one made for just that band, with
// This band only, reads BAND ONLY. It used to read "SLOT 5", which told nobody what it was.
static const char *dt_cal_label(int slot, int b) {
  const char *n = dt_slot_name(slot);
  const properties_t *p = get_properties(slot);
  freq_t lo, hi;
  dt_view_range(b, &lo, &hi);
  return p && n[0] == 'S' && n[1] == 'L' && p->_cal_frequency0 == lo && p->_cal_frequency1 == hi ? CN("BAND ONLY", "仅本段") : n;
}
#else
#define dt_cal_label(slot, b) dt_slot_name(slot)
#endif

static void dt_tune_leave(void);
static int dt_sd_restore(uint8_t mark);
static float dt_cx_len_m(void);
static bool dt_cx_vf_ok(void);
#if defined(DT_FV2) && !defined(DT_FV3) && !defined(DT_F1)   // the boards with the USB console
#define DT_PC_MODE
// PC CONNECTED (the F V2's USB console): a command from the computer takes the screen, and DipStick's own
// sweeping stops (dipstick.c). Keys and touch do nothing meanwhile: the computer ends it. 3 s after its
// last command finished, or once the USB link is down (a bus reset), the screen comes back as it was.
#define DT_PC_QUIET_MS 3000u
static void dt_render(void);
static struct { bool active; uint8_t view, sel; systime_t last; uint16_t sweeps; char cmd[25]; } dt_pc;
bool dt_pc_active(void) { return dt_pc.active; }
// A scan that measures counts as a sweep: no mask (stock style, then data), or one asking for S11 or S21.
// NanoVNA-Saver's frequencies-only scan (mask 0b001) that goes with each sweep is not counted.
static bool dt_pc_is_sweep(const char *l) {
  if (strncmp(l, "scan", 4) || (l[4] != ' ' && l[4])) return false;
  const char *last = NULL; int words = 0;
  for (const char *p = l + 4; *p; p++) if (*p != ' ' && (p[-1] == ' ')) { last = p; words++; }
  if (words < 4) return true;
  unsigned m = 0;
  if (last[0] == '0' && (last[1] == 'b' || last[1] == 'B')) for (const char *p = last + 2; *p == '0' || *p == '1'; p++) m = m * 2 + (unsigned)(*p - '0');
  else for (const char *p = last; *p >= '0' && *p <= '9'; p++) m = m * 10 + (unsigned)(*p - '0');
  return (m & 6) != 0;
}
void dt_pc_command(const char *line) {
  if (!dt_pc.active) {
    dt_pc.active = true;
    dt_pc.view = U.view; dt_pc.sel = U.sel;          // put back as it was: no dt_go, so Tune Mode, pickers and the rest keep their state
    U.view = V_PC;
  }
  size_t n = 0;
  for (; line[n] && n < sizeof dt_pc.cmd - 1; n++) dt_pc.cmd[n] = line[n];
  dt_pc.cmd[n] = 0;
  if (dt_pc_is_sweep(line)) dt_pc.sweeps++;
  dt_pc.last = chVTGetSystemTimeX();
  U.dirty = true;
}
static void dt_pc_leave(void) {
  if (!dt_pc.active) return;
  dt_pc.active = false;
  if (U.view == V_PC) { U.view = dt_pc.view; U.sel = dt_pc.sel; }
  U.dirty = true;
}
// A command has finished (a long scan can take seconds): the quiet counts from here
void dt_pc_done(uint32_t now_ms) { if (dt_pc.active) dt_pc.last = now_ms; }
// true on the call that ends PC mode: the console's session ends with it (dipstick.c undoes pause)
bool dt_pc_tick(uint32_t now_ms, int usb_up) {
  bool ended = dt_pc.active && (!usb_up || now_ms - dt_pc.last >= DT_PC_QUIET_MS);
  if (ended) dt_pc_leave();
  if (U.dirty && U.active) dt_render();
  return ended;
}
#endif

static void dt_go(uint8_t view, uint8_t sel) {
  if (view != U.view) DT_LOG("view %d -> %d", U.view, view);
  if (U.view == V_TUNE && view != V_TUNE && view != V_KEYPAD && view != V_HELP) dt_tune_leave();   // keypad and help stay in Tune Mode
#ifdef DT_S21
  // Loss / Gain sweeps its own range with its own calibration: leaving it (not for its help page)
  // puts the band back as Antenna Check has it
  if (U.view == V_CHART && U.chart == DT_CHART_LOSS && view != V_CHART && view != V_HELP && dt_band >= 0) {
    dt_select_band(dt_band);
    U.have = false;
  }
#endif
  U.cab_pick = 0;
  U.vf_edit = 0;
  U.about_taps = 0;
  U.cal_armed = 0;
#ifdef DT_CAL_MANAGE
  U.clr_armed = 0;
#endif
  U.sd_armed = 0; U.dfu_armed = 0;                 // Settings: "press again" does not outlive the screen
  U.view = view;
  U.sel = sel;
  U.dirty = true;
}

static void dt_save_config(void) { config_save(); }

static void dt_set_keys(const char *a, const char *b, const char *c, const char *d) {
  M.keys[0] = a; M.keys[1] = b; M.keys[2] = c; M.keys[3] = d; M.keys[4] = NULL;
}

static void dt_apply_rotation(void) {
  lcd_set_rotation((DT_CFG_FLAGS & DT_FLAG_ROT_ALT) ? DT_ROT_PORTRAIT_ALT : DT_ROT_PORTRAIT);
}

static void dt_restore_landscape(void) {
#ifdef __FLIP_DISPLAY__
  lcd_set_flip(VNA_MODE(VNA_MODE_FLIP_DISPLAY));
#else
  lcd_set_rotation(0);
#endif
}

// ui.c turns the screen with these around the stock screens laid out for
// landscape (touch calibration, touch test, firmware update), so the USB
// commands get the same result as the Settings row. Not for the classic screens.
void dt_ui_landscape(bool on) {
  if (!U.active) return;
  if (on) { dt_restore_landscape(); return; }
  dt_apply_rotation();
  U.dirty = true;
}
// The message box is drawn over the portrait screen: redraw it afterwards
void dt_ui_redraw(void) { U.dirty = true; }

//------------------------------------------------------------------------------
// Saved results: up to DT_SAVED_MAX records in one flash page, oldest first.
// Read straight from flash (no RAM copy); every change rewrites the page,
// built in spi_buffer, which is free outside of drawing.
//------------------------------------------------------------------------------
#define DT_SAVED_MAX   10
#define DT_SAVED_MAGIC 0xD75Au
typedef struct {
  uint16_t magic, seq;
  uint8_t band, curve_n;
  uint16_t swr100;
  freq_t f_dip, f0, f1;
  uint16_t curve[DT_CURVE_MAX];         // SWR x100, 65535 = off scale
  uint16_t check;
  uint16_t pad;
} dt_saved_t;

#ifndef DT_SAVED_AREA                   // the PC simulator brings its own
#define DT_SAVED_AREA     ((const dt_saved_t *)DT_RESULTS_ADDR)
#define DT_SAVED_WRITE(buf) flash_program_half_word_buffer((uint16_t *)DT_RESULTS_ADDR, (uint16_t *)(buf), DT_RESULTS_SIZE)
#endif

_Static_assert(DT_SAVED_MAX * sizeof(dt_saved_t) <= DT_RESULTS_SIZE, "saved results must fit one page");
_Static_assert(DT_RESULTS_SIZE <= sizeof spi_buffer, "spi_buffer holds the page image");

#ifdef DT_CUSTOM_RANGE
// Custom range (DT-2.0). What is stored never holds its dt_bands[] index, which moves when a
// preset is added: the power-on band is DT_BAND_CFG_CUSTOM and a saved result's band byte is
// DT_SAVED_BAND_CUSTOM. A DipStick from before the custom range reads the first as "no band".
// It takes the second for the end of the saved list, so it shows the results before that one.
#define DT_BAND_CFG_CUSTOM   31
#define DT_SAVED_BAND_CUSTOM 0xFE
#define dt_band_cfg(b)       ((b) == DT_BAND_CUSTOM ? DT_BAND_CFG_CUSTOM : (b) + 1)
#define dt_saved_band(b)     ((b) == DT_BAND_CUSTOM ? DT_SAVED_BAND_CUSTOM : (b))
#define dt_saved_index(r)    ((r)->band == DT_SAVED_BAND_CUSTOM ? DT_BAND_CUSTOM : (r)->band)
#define dt_saved_band_ok(r)  ((r)->band < DT_BAND_COUNT || (r)->band == DT_SAVED_BAND_CUSTOM)
// The range itself is kept at the end of the saved-results page, past the ten records: the
// config has no spare byte left. dt_saved_image() writes it from dt_custom_lo/hi, so every
// change to the page carries it along, and dt_custom_load() reads it back at start-up.
typedef struct { uint16_t magic, check; freq_t lo, hi; } dt_custom_rec_t;
#define DT_CUSTOM_MAGIC      0xC57Au
#define DT_CUSTOM_MIN_SPAN   10000                   // 10 kHz
#define DT_CUSTOM_REC_OFS    (DT_RESULTS_SIZE - sizeof(dt_custom_rec_t))
_Static_assert(DT_SAVED_MAX * sizeof(dt_saved_t) + sizeof(dt_custom_rec_t) <= DT_RESULTS_SIZE, "the custom range fits after the saved results");
static uint16_t dt_custom_sum(freq_t lo, freq_t hi) { uint32_t x = lo * 31u + hi; return (uint16_t)(x ^ (x >> 16) ^ 0x5AD7u); }
// A range DipStick can sweep: inside what the unit reaches, the end above the start, 10 kHz or more
static bool dt_custom_ok(freq_t lo, freq_t hi) {
  return lo >= DT_KP_MIN && hi <= FREQUENCY_MAX && hi > lo && hi - lo >= DT_CUSTOM_MIN_SPAN;
}
#else
#define dt_band_cfg(b)       ((b) + 1)
#define dt_saved_band(b)     (b)
#define dt_saved_index(r)    ((r)->band)
#define dt_saved_band_ok(r)  ((r)->band < DT_BAND_COUNT)
#endif

static uint16_t dt_saved_sum(const dt_saved_t *r) {
  const uint16_t *w = (const uint16_t *)r;
  uint16_t sum = 0x5AD7;
  for (unsigned i = 0; i < offsetof(dt_saved_t, check) / 2; i++) sum = (uint16_t)(sum * 31 + w[i]);
  return sum;
}

static bool dt_saved_ok(const dt_saved_t *r) {
  return r->magic == DT_SAVED_MAGIC && r->check == dt_saved_sum(r) && dt_saved_band_ok(r) &&
         r->curve_n <= DT_CURVE_MAX;
}

// Records are kept packed from the start of the page
static int dt_saved_count(void) {
  int n = 0;
  while (n < DT_SAVED_MAX && dt_saved_ok(&DT_SAVED_AREA[n])) n++;
  return n;
}

static const dt_saved_t *dt_saved_find(uint16_t seq) {
  int n = dt_saved_count();
  for (int i = 0; i < n; i++) if (DT_SAVED_AREA[i].seq == seq) return &DT_SAVED_AREA[i];
  return NULL;
}

// Build the page image in spi_buffer from the old records except `skip`
// (-1 none). Returns the number copied; the next record slot is free.
static int dt_saved_image(int skip) {
  dt_saved_t *img = (dt_saved_t *)spi_buffer;
  memset(img, 0xFF, DT_RESULTS_SIZE);
  int n = dt_saved_count(), k = 0;
  for (int i = 0; i < n; i++) if (i != skip) img[k++] = DT_SAVED_AREA[i];
#ifdef DT_CUSTOM_RANGE
  if (dt_custom_hi > dt_custom_lo) {               // the custom range rides at the end of the page
    dt_custom_rec_t *c = (dt_custom_rec_t *)((uint8_t *)spi_buffer + DT_CUSTOM_REC_OFS);
    c->magic = DT_CUSTOM_MAGIC; c->lo = dt_custom_lo; c->hi = dt_custom_hi;
    c->check = dt_custom_sum(c->lo, c->hi);
  }
#endif
  return k;
}

#ifdef DT_CUSTOM_RANGE
// The custom range as it was last kept, or none. Run once at start-up, before anything writes the page.
static void dt_custom_load(void) {
  const dt_custom_rec_t *c = (const dt_custom_rec_t *)((const uint8_t *)DT_SAVED_AREA + DT_CUSTOM_REC_OFS);
  dt_custom_lo = dt_custom_hi = 0;
  if (c->magic == DT_CUSTOM_MAGIC && c->check == dt_custom_sum(c->lo, c->hi) && dt_custom_ok(c->lo, c->hi)) {
    dt_custom_lo = c->lo; dt_custom_hi = c->hi;
  }
}
// Make lo..hi the custom range and keep it (one flash write, none if it is the same range)
static void dt_custom_set(freq_t lo, freq_t hi) {
  if (lo == dt_custom_lo && hi == dt_custom_hi) return;
  dt_custom_lo = lo; dt_custom_hi = hi;
  dt_saved_image(-1);
  DT_SAVED_WRITE(spi_buffer);
}
// "40.000" for 40 MHz: MHz to the nearest kHz, in whole numbers (a float loses the kHz above 100 MHz)
static char *dt_fmt_mhz3(char *p, freq_t hz) {
  uint32_t khz = (hz + 500) / 1000;
  p = dt_fmt_uint(p, khz / 1000);
  *p++ = '.';
  *p++ = (char)('0' + khz / 100 % 10); *p++ = (char)('0' + khz / 10 % 10); *p++ = (char)('0' + khz % 10);
  *p = 0;
  return p;
}
#endif

static void dt_saved_delete(int i) {
  dt_saved_image(i);
  DT_SAVED_WRITE(spi_buffer);
}

// Save the current Antenna Check result; returns its list position or -1
static int dt_saved_add(void) {
  if (!U.have || !(U.res.flags & DTM_VALID) || (U.res.flags & DTM_OPEN) || dt_band < 0) return -1;
  int n = dt_saved_count();
  uint16_t seq = 0;
  for (int i = 0; i < n; i++) if (DT_SAVED_AREA[i].seq > seq) seq = DT_SAVED_AREA[i].seq;
  int k = dt_saved_image(n >= DT_SAVED_MAX ? 0 : -1);   // full: the oldest goes
  dt_saved_t *r = (dt_saved_t *)spi_buffer + k;          // built in place, no RAM copy
  memset(r, 0, sizeof *r);
  r->magic = DT_SAVED_MAGIC; r->seq = (uint16_t)(seq + 1) ? (uint16_t)(seq + 1) : 1;   // 0 means none
  r->band = dt_saved_band(dt_band); r->f_dip = U.res.f_dip; r->f0 = frequency0; r->f1 = frequency1;
  r->swr100 = U.res.swr < 600.0f ? (uint16_t)(U.res.swr * 100.0f + 0.5f) : 65535;
  int pts = sweep_points < DT_CURVE_MAX ? sweep_points : DT_CURVE_MAX;
  for (int i = 0; i < pts; i++) {
    float v = dt_swr_point(i * (sweep_points - 1) / (pts - 1));
    r->curve[i] = v < 600.0f ? (uint16_t)(v * 100.0f + 0.5f) : 65535;
  }
  r->curve_n = pts;
  r->check = dt_saved_sum(r);
  DT_SAVED_WRITE(spi_buffer);
  return k;
}

// "1.20 · 14.050" for a record (MHz, like the multi-band scan)
static void dt_saved_text(char *t, const dt_saved_t *r) {
  if (r->swr100 >= 999) { strcpy(t, CN("HIGH", "偏高")); return; }
  char *p = dt_fmt_fixed(t, r->swr100 / 100.0f, 2);
  *p++ = ' '; *p++ = '\x80'; *p++ = ' ';
  dt_fmt_fixed(p, r->f_dip / 1e6f, r->f_dip >= 100000000 ? 2 : 3);
}

//------------------------------------------------------------------------------
// Model building
//------------------------------------------------------------------------------
static const char *const dt_menu_notes[] = {
  CN("Big SWR at your target, best SWR, 2:1 width and a trim hint for the chosen band.", "所选波段：目标处驻波比、最佳驻波比、2:1 带宽和修剪提示。"),
  CN("Best SWR in every band of a group, one sweep each. Good for multiband antennas.", "逐段扫描一组内各波段的最佳驻波比，每段一扫。适合多波段天线。"),
  CN("One frequency, live: SWR, impedance and L or C. For adjusting a tuner, a whip or a match.", "单频实时测量：驻波比、阻抗与电感/电容。适合调谐器、拉杆或匹配网络。"),
  CN("SWR across the band with a marker. Jog moves it, tap the chart to jump.", "带标记的波段驻波比曲线。旋钮移动标记，点图可跳转。"),
  CN("Length, loss and open or shorted far end of a coax run. Leave the far end open.", "同轴电缆的长度、损耗及末端开路/短路状态。末端保持开路。"),
  CN("Results you saved in Antenna Check. Lay one over a live sweep to see what changed.", "天线检查中保存的结果。叠加到实时扫描上查看变化。"),
  CN("Step-by-step open, short and load calibration on PORT 1.", "在端口 1 上逐步完成开路、短路和负载校准。"),
  CN("The Smith and R + jX charts and Coax Test, for when you want more than SWR.", "史密斯图、R + jX 图与同轴测试，满足超越驻波比的需求。"),
#ifdef DT_FV2_DIMMER
  CN("Theme, brightness, screen orientation, jog direction, touch calibration and reference.", "主题、亮度、屏幕方向、旋钮方向、触摸校准和参考阻抗。"),
#else
  CN("Theme, brightness, screen orientation, jog direction, touch calibration and SD backup.", "主题、亮度、屏幕方向、旋钮方向、触摸校准和 SD 备份。"),
#endif
};
_Static_assert(sizeof dt_menu_notes / sizeof dt_menu_notes[0] == M_COUNT, "one note per main menu entry");
static const char *const dt_adv_notes[] = {
  CN("Impedance on the Smith chart, with the 2:1 circle and a marker.", "史密斯图阻抗，含 2:1 圆和标记。"),
  CN("Resistance and reactance across the band, with a marker.", "波段内的电阻与电抗曲线，带标记。"),
  CN("A cable's impedance (Z0) from open and shorted readings, and its VF if you know the length.", "由开路和短路读数求电缆阻抗 (Z0)，输入长度还可求 VF。"),
#ifdef DT_S21
  CN("Loss or gain through whatever joins PORT 1 to PORT 2, across the band or wide. Needs the THRU step.", "端口 1 到端口 2 之间器件的损耗或增益，波段或宽带。需要直通步骤。"),
  CN("Connect a filter between PORT 1 and PORT 2: what it passes, how much it loses and what it blocks.", "将滤波器接在端口 1 与 2 之间：通带、损耗和阻带。"),
  CN("A common-mode choke between the two ports: how much it blocks on every band, 160m to 2m.", "接在两端口间的共模扼流圈：各波段（160m 到 2m）的抑制量。"),
#endif
};
_Static_assert(sizeof dt_adv_notes / sizeof dt_adv_notes[0] == A_COUNT, "one note per Advanced entry");

// Help pages: '#' starts a heading line, '\n' a new paragraph
static const char *dt_help_text(uint8_t view) {
  switch (view) {
  case V_ADV:      return CN("#ADVANCED\nThe screens here go further than SWR: the Smith chart and R + jX across the band, each with a marker, and Coax Test for a cable's impedance.\n", "#高级\n这里的功能超越驻波比：带标记的史密斯图和 R + jX 曲线，以及测电缆阻抗的同轴测试。\n")
#ifdef DT_S21
                          CN("#PORT 2\nLoss / Gain, Filter Check and Choke Check measure what gets from PORT 1 to PORT 2. They need the THRU step of the calibration, and ask for it.\n", "#端口 2\n损耗 / 增益、滤波器检查和扼流圈检查测量端口 1 到 2 的传输。它们需要校准的直通步骤，并会提示。\n")
#endif
                          CN("Nothing here is needed to check an antenna. Antenna Check does that. Hold the push, or press MENU, to return to the main menu.", "检查天线不需要这些功能，用天线检查即可。长按或按菜单返回主菜单。");
  case V_MENU:     return
#ifdef DT_FV2
                          CN("#GETTING AROUND\nThe left and right keys move (hold one to keep going), the middle key opens. Hold the middle key to go back. Where a screen says jog, it means those keys.\n", "#操作\n左右键移动（按住连续移动），中键打开，长按中键返回。屏幕上的“旋钮”即这些键。\n")
                          CN("You can also tap rows and the keys along the bottom. Tap a title with a ? for its help page.\n", "也可点击列表行和底部按键。点击带 ? 的标题打开帮助。\n")
#else
                          CN("#GETTING AROUND\nRoll the jog to move (hold it to keep going), push it to open. Hold the push to go back. You can also tap rows and the keys along the bottom. Tap a title with a ? for its help page.\n", "#操作\n滚动旋钮移动（按住连续），按下打开，长按返回。也可点击列表行和底部按键。点击带 ? 的标题打开帮助。\n")
#endif
#ifdef DT_V2
                          CN("#FIRST TIME\nCalibrate once per range with the OPEN, SHORT and LOAD from the box. Until then no reading can be trusted.", "#首次使用\n每个范围请用套件中的开路、短路、负载校准一次。此前读数不可信。");
#else
                          CN("#FIRST TIME\nCalibrate once per range with the OPEN, SHORT and LOAD from the box. Until then the built-in STARTER calibrations give rough readings.", "#首次使用\n每个范围请用套件中的开路、短路、负载校准一次。此前内置起始校准仅提供粗略读数。");
#endif
  // (a paragraph must stay under 200 characters, and a page must fit above the keys: the simulator checks both)
  case V_CHECK:    return CN("#ANTENNA CHECK\nThe big number is the SWR at your TARGET, rated GOOD / OK / HIGH and with up to five squares. BEST SWR is the lowest point of the sweep and where it is.\n", "#天线检查\n大数字是目标频率处的驻波比，按好 / 尚可 / 偏高评级并显示至多五格。最佳驻波比是扫描最低点及其频率。\n")
                          CN("#TARGET AND MODE\nMODE is what you'll use the band for (CW, DIGITAL, SSB, AM, FM). TARGET moves to the middle of that part of the band plan for your ITU region (Settings).\n", "#目标与模式\n模式是该波段的用途（CW、数字、SSB、AM、FM）。目标会移到 ITU 区域（设置）波段规划中该模式的中点。\n")
#ifdef DT_CUSTOM_RANGE
                          CN("Push the jog or tap MODE for the next mode. Roll the jog to nudge the TARGET, or tap it to type any frequency, in this band or not. RESET puts it back.\n", "按旋钮或点模式切换下一个模式。滚旋钮微调目标，或点它输入任意频率（可不在本波段）。重置可复原。\n")
#else
                          CN("Push the jog or tap MODE for the next mode. Roll the jog to nudge the TARGET, or tap it to type an exact frequency; RESET there puts it back.\n", "按旋钮或点模式切换下一个模式。滚旋钮微调目标，或点它输入精确频率；在那里重置可复原。\n")
#endif
                          CN("#TRIMMING\nSHORTEN: the dip is below your target, so the antenna is too long. LENGTHEN: it is too short.\n", "#修剪\n缩短：谐振点低于目标，说明天线过长。加长：说明过短。\n")
                          CN("#KEYS\nThe arrows step bands, BAND opens the list, SAVE keeps the result to compare later.", "#按键\n箭头切换波段，波段打开列表，保存保留结果以便以后对比。");
  case V_MULTI:    return CN("#MULTI-BAND SCAN\nSweeps every band of a group, one at a time, and shows the best SWR and its frequency in each. Good for fan dipoles, EFHWs and verticals.\nGROUP picks HF, VHF/UHF, LoRa or other services. Select a band to open it in Antenna Check.", "#多段扫描\n逐段扫描一组内的所有波段，显示各段最佳驻波比及频率。适合扇形偶极、端馈和垂直线天线。\n分组选择 HF、VHF/UHF、LoRa 或其他业务。选择波段可在天线检查中打开。");
  case V_COAXT:    return CN("#COAX TEST\nMeasures a cable's impedance (Z0) and, if you know its real length, its velocity factor (VF). Handy for unmarked coax and home-made lines.\n", "#同轴测试\n测量电缆阻抗 (Z0)；若知道实际长度，还可求速度因子 (VF)。适合无标识同轴和自制线缆。\n")
                          CN("Measure with the far end open, then shorted: Z0 = square root of (Z open x Z short), so it needs no length or VF. Needs the HF calibration (and VHF/UHF for short cables).\n", "先末端开路测量，再短路：Z0 = sqrt(开路 Z x 短路 Z)，无需长度或 VF。需要 HF 校准（短电缆还需 VHF/UHF）。\n")
                          CN("USE VF saves the measured VF as Cable Check's custom VF.", "采用 VF 会把测得的 VF 保存为电缆检测的自定义 VF。");
  case V_TUNE:     return CN("#TUNE MODE\nOne frequency, measured live: for adjusting a tuner, a matching network or a whip while you watch.\n", "#调谐模式\n单频实时测量：便于边看边调谐器、匹配网络或拉杆天线。\n")
                          CN("FREQ (or tap the frequency) to type one in. The jog and ", "按频率（或点频率）输入。旋钮和 ") MINUS CN(" / + move it by the STEP. The white line on the meter is the best SWR seen since you arrived.", " / + 按步进移动。表上白线是进入后见过的最佳驻波比。");
  case V_CABLE:    return CN("#CABLE CHECK\nConnect the coax to PORT 1 with the far end open (nothing on it). Press COAX, tap a cable or press CUSTOM, then press MEASURE.\n", "#电缆检测\n将同轴接到端口 1，末端开路（不接任何东西）。按同轴，选电缆或按自定义，再按测量。\n")
                          CN("Length comes from the coax's velocity factor, so the right type matters.\n", "长度由电缆速度因子决定，因此型号很重要。\n")
                          CN("Loss is one way through the whole run: on the band you last used, and for every band under TABLE. The LoRa rows need a LoRa / 33cm calibration.\n", "损耗是整根电缆的单程损耗：显示上次所用波段，表格中列出各波段。LoRa 行需要 LoRa / 33cm 校准。\n")
                          CN("If the far end reads as a SHORT, the length shown is the distance to it: look for a short or a crushed spot there.", "若末端读作短路，显示长度即到短路点的距离：去那里查短路或压损。");
#ifdef DT_S21
  case V_FILTER:   return CN("#FILTER CHECK\nConnect the filter between PORT 1 and PORT 2 with two cables and press MEASURE. Pick the band the filter is for first (Antenna Check, BAND).\n", "#滤波器检查\n用两根电缆把滤波器接在端口 1 与 2 之间，按测量。先选滤波器所在波段（天线检查 > 波段）。\n")
                          CN("It says what kind of filter it is, how much it loses on your band, where it passes (down 3 dB at the edges) and what it does at half, twice and three times your frequency.\n", "显示滤波器类型、所在波段损耗、通带（边缘下降 3 dB）以及半倍、两倍和三倍频率处的特性。\n")
                          CN("CHART shows the whole curve.\n", "图表显示完整曲线。\n")
                          CN("#THRU\nThe ports must be calibrated together once: join PORT 1 to PORT 2 with the cables you will use, without the filter. THRU asks for it.", "#直通\n两端口必须一起校准一次：用实际线缆把端口 1 接到端口 2（不接滤波器）。直通会提示此步骤。");
  case V_CHOKE:    return CN("#CHOKE CHECK\nHow much a common-mode choke blocks on each band, 160m to 10m on HF ALL and 6m and 2m on VHF/UHF. More dB down is better: 30 dB is about 3 k", "#扼流圈检查\n共模扼流圈在各波段的抑制量：HF 全段的 160m 到 10m，以及 VHF/UHF 的 6m 和 2m。dB 越低越好：30 dB 约 3 k") OHM CN(", a good choke.\n", "，就是好扼流圈。\n")
                          CN("#CONNECTING IT\nThe signal must go through the SHIELD, not the inside of the coax. Join the shield at one end of the choke to the center pin of PORT 1, and the shield at the other end to the center pin of PORT 2.\n", "#连接方法\n信号必须经过屏蔽层，而不是同轴线芯。把扼流圈一端的屏蔽层接到端口 1 芯线，另一端屏蔽层接到端口 2 芯线。\n")
                          CN("Two short clip leads will do. For a choke wound with two wires, join both wires together at each end.\n", "两根短鳄鱼夹即可。双线绕制的扼流圈，请在每端把两根线并接。\n")
#ifdef DT_CHOKE_JIG
                          CN("#6M AND 2M\nOn 6m and 2m the leads are part of what is measured. MEASURE there reads them first: joined, then parted.\n", "#6m 和 2m\n6m、2m 上引线本身也参与测量。这里的测量会先读引线：先并接，再分开。\n")
#endif
                          CN("Select a band to see its curve in Loss / Gain.", "选择波段即可在损耗 / 增益中查看曲线。");
#endif
  case V_CHART:
#ifdef DT_S21
    if (U.chart == DT_CHART_LOSS)
                   return CN("#LOSS / GAIN\nWhat gets from PORT 1 to PORT 2, in dB: 0 is everything, ", "#损耗 / 增益\n端口 1 到 2 的传输，单位 dB：0 为全部通过，") MINUS CN("20 is a hundredth of the power. Above 0 is gain. For filters, attenuators, cable loss and chokes.\n", "20 表示功率的百分之一。大于 0 为增益。适合滤波器、衰减器、电缆损耗和扼流圈。\n")
                          CN("Roll the jog to move the marker or tap the chart. WIDE shows from a third of the band's frequency to three times it, BAND the band itself. FILTER reads the curve for you.\n", "滚旋钮移动标记或点图。宽带显示从波段频率的三分之一到三倍，波段显示波段本身。滤波会替你解读曲线。\n")
                          CN("#THRU\nThe ports must be calibrated together once: join PORT 1 to PORT 2 with the cables you will use, and nothing between. THRU asks for it.\n", "#直通\n两端口必须一起校准一次：用实际线缆把端口 1 接到端口 2，中间不接东西。直通会提示此步骤。\n")
                          CN("The H4 cannot tell less than about ", "H4 无法分辨小于约 ") MINUS CN("60 dB from nothing (less above 300 MHz).", "60 dB 的信号（300 MHz 以上更差）。");
#endif
                   return CN("#CHARTS\nSWR, Smith and R + jX across the band. Roll the jog to move the marker or tap the chart; its readings are at the top.\nPush the jog or press CHART for the next chart. The arrows step bands.\n", "#图表\n波段内的驻波比、史密斯图和 R + jX。滚旋钮移动标记或点图；读数在顶部。\n按旋钮或按图表切换下一图。箭头切换波段。\n")
                          CN("On the Smith chart the green circle is SWR 2:1: inside it is under 2.", "史密斯图上绿圆为驻波比 2:1：圆内小于 2。");
  case V_SAVED:    return CN("#SAVED RESULTS\nResults you saved in Antenna Check. Select one to lay its curve under a live sweep and see what your last change did.", "#已存结果\n天线检查中保存的结果。选一项可把曲线叠到实时扫描下，查看上次调整效果。");
#ifdef DT_CUSTOM_RANGE
  case V_CUSTOM:   return CN("#CUSTOM RANGE\nA band of your own, for a frequency that is not in the lists. Tap Start and End to type them, then Use this range.\n", "#自定义范围\n自建波段，用于列表中没有的频率。点起点和终点输入，再按使用此范围。\n")
                          CN("Antenna Check, the charts and Tune Mode then work on it, and the sweep shows exactly what you typed.\n", "天线检查、图表和调谐模式随后都作用于它，扫描严格按输入范围。\n")
                          CN("#CALIBRATION\nIt uses a calibration that covers the whole range. If none does, Calibrate opens, with This band only for just this range.\n", "#校准\n它使用覆盖整个范围的校准。若没有，会打开校准，并可用仅此波段针对该范围。\n")
#if defined(DT_V2) && defined(DT_CAL_EVERYTHING)   // (a port without it still has the line below: to be dropped with its next test file)
                          CN("Or calibrate 1 MHz to 1 GHz once: any range inside it then opens without that, with rough readings.\n", "或校准一次 1 MHz 至 1 GHz：其内任意范围无需再校准即可打开，读数为粗略值。\n")
#else
                          CN("Or calibrate Everything once: any range from 1.5 to 1000 MHz then opens without that, with rough readings.\n", "或校准一次全部频率：1.5 至 1000 MHz 内任意范围无需再校准即可打开，读数为粗略值。\n")
#endif
                          CN("One range is kept, also when the unit is off. In Antenna Check the arrows step to the amateur band above or below it.", "只保留一个范围，关机后仍在。天线检查中箭头会切到其上方或下方的业余波段。");
#endif
  case V_SETTINGS: return CN("#SETTINGS\nReference 75 ", "#设置\n参考 75 ") OHM CN(" is for TV coax and 75 ", " 用于电视同轴和 75 ") OHM CN(" antennas: SWR and the Smith chart are worked out against 75 ", " 天线：驻波比和史密斯图按 75 ") OHM CN(". Calibrate with your normal 50 ", " 计算。用常规 50 ") OHM CN(" LOAD as usual.\n", " 负载校准。\n")
                          CN("#ITU REGION\nPicks the IARU band plan for Antenna Check MODE targets and for band edges that differ by region (40m, 80m, 160m, 2m, 70cm). Region 2 is the Americas default.\n", "#ITU 区域\n为天线检查的模式目标和随区域不同的波段边界（40m、80m、160m、2m、70cm）选择 IARU 波段规划。区域 2 为美洲默认。\n")
                          CN("#TOUCH CALIBRATION\nUse the stylus or a fingernail, not a fingertip, or taps land a little off.\n", "#触摸校准\n请用触笔或指甲，不要用指腹，否则点击会略偏。\n")
#ifndef DT_V2
                          CN("#SD CARD\nBack up to SD copies every calibration to the card's DIPSTICK folder.", "#SD 卡\n备份到 SD 会把每个校准复制到卡的 DIPSTICK 文件夹。")
#endif
                          ;
  }
  return NULL;
}

#ifdef DT_RES_MARK
// Where X crosses zero (#76). The reflection's imaginary part is zero there too, series or
// parallel, and is a smooth line through both, which X is not at a parallel resonance. Only a
// change of sign clear of a small dead band counts, so noise around zero is not a string of
// resonances; the crossing itself is the last one in the raw values before it, so a flat X
// that hovers near zero (a 40m vertical, say) is not read as a straight line across the gap.
// k: the marker's sweep point. The line under the chart describes the crossing nearest it.
static void __attribute__((noinline)) dt_res_find(int k) {
  float bd = 1e9f, bp = 0, gl = 0, pg = 0, pr = 0, ga = 0, gb = 0, ra = 0, rb = 0, gr, gi, r, x;
  int n = 0, c = 0;
  for (int i = 0; i < sweep_points; i++) {
    dt_point(i, &gr, &gi, &r, &x);                            // gamma against the charts' 50 or 75 ohm
    if (i && pg * gi <= 0) { c = i - 1; ga = pg; gb = gi; ra = pr; rb = gr; }   // raw crossing
    pg = gi; pr = gr;
    if (!(fabsf(gi) > DT_RES_DEAD)) continue;                 // NaN is skipped too
    if (gl * gi < 0 && n < DT_RES_MAX) {                      // a crossing since the last clear point
      float t = ga != gb ? ga / (ga - gb) : 0.5f, p = (float)c + t;
      float d = fabsf(p - (float)k);
      if (d < bd) { bd = d; bp = p; M.res_sel = n; }
      M.res_x[n++] = U.chart == DT_CHART_SMITH ? ra + t * (rb - ra) : p / (float)(sweep_points - 1);
    }
    gl = gi;
  }
  M.res_n = n;
  M.res_f = frequency0 + (uint32_t)(bp * (float)getFrequencyStep() + 0.5f);
  dt_at_freq(M.res_f, &M.res_swr, &M.res_r, &x);              // the nearest point's
}
#endif
static void dt_build_model(void) {
  memset(&M, 0, sizeof M);
  M.theme = DT_THEME_IDX;
  M.battery = dt_battery_pct();
  M.cal = -1;
  M.sel = U.sel;
  M.z75 = (DT_CFG_FLAGS & DT_FLAG_Z75) != 0;
  M.help = dt_help_text(U.view) != NULL;
  switch (U.view) {
  case V_HELP:
    M.screen = DT_SCR_HELP; M.title = CN("HELP", "帮助");
    M.note = dt_help_text(U.help_from);
    M.help = 0;
#if DT_SMALL
    {                                              // 2.8": the text comes in pages, MORE turns them
      static char t[] = CN("HELP 1/1", "帮助 1/1");
      int n = dt_help_pages(M.note);
      if (n > 1) { t[5] = (char)('1' + U.sel); t[7] = (char)('0' + n); M.title = t; }
      dt_set_keys(CN("BACK", "返回"), n > 1 ? CN("MORE", "更多") : NULL, NULL, NULL);
    }
#else
    dt_set_keys(CN("BACK", "返回"), NULL, NULL, NULL);
#endif
    break;
  case V_MENU: {
    static const char *const labels[M_COUNT] = {CN("Antenna Check", "天线检查"), CN("Multi-band Scan", "多段扫描"), CN("Tune Mode", "调谐模式"), CN("SWR Chart", "驻波比图"), CN("Cable Check", "电缆检测"),
                                                CN("Saved Results", "已存结果"), CN("Calibrate", "校准"), CN("Advanced", "高级"), CN("Settings", "设置")};
    bool any_cal = dt_own_cal();                   // starters alone still say START HERE
    M.screen = DT_SCR_MENU; M.title = CN("MAIN MENU", "主菜单"); M.numbered = 1;
    M.cal = dt_cal_state();
    for (int i = 0; i < M_COUNT; i++) M.items[i].label = labels[i];
    M.items[M_CHECK].value = dt_band >= 0 ? dt_band_label(dt_band) : NULL;
    M.items[M_MULTI].value = dt_groups[U.multi_group].name;
    M.items[M_TUNE].value = CN("one freq", "单频");
    M.items[M_CABLE].value = dt_vf_on() ? CN("Custom", "自定义") : dt_coax[DT_COAX_IDX].name;
#ifdef DT_CJK
    { static char cnt[24]; int n = dt_saved_count();
#else
    { static char cnt[10]; int n = dt_saved_count();
#endif
      if (n) { char *p = dt_fmt_uint(cnt, n); strcpy(p, CN(" saved", " 已保存")); M.items[M_SAVED].value = cnt; }
      else M.items[M_SAVED].value = CN("none", "无"); }
    M.items[M_SWR].value = dt_band >= 0 ? dt_band_label(dt_band) : NULL;
    M.items[M_ADV].value = CN("charts, coax", "图表、电缆");
    M.items[M_CAL].value = !any_cal ? CN("START HERE", "从此开始") : dt_cal_state() == 1 ? CN("OK", "正常") : CN("NEEDED", "待校准");
    M.items[M_CAL].value_good = any_cal && dt_cal_state() == 1;
    M.items[M_CAL].value_warn = !M.items[M_CAL].value_good;
    M.n_items = M_COUNT;
#ifdef DT_FV2
    if (dt_owner[0]) M.owner = dt_owner;
#endif
    M.note = !any_cal ? (dt_any_cal_slot() >= 0
                          ? CN("Starter calibrations let you measure now, roughly. Calibrate with your kit for real accuracy: about a minute per range.", "起始校准可立即粗略测量。用套件校准可获得真实精度：每个范围约一分钟。")
                          : CN("No calibration saved yet. Start with Calibrate: it takes about a minute and you only do it once.", "尚未保存校准。请从校准开始：约一分钟，只需做一次。"))
                      : dt_menu_notes[U.sel < M_COUNT ? U.sel : 0];
    dt_set_keys(CN("BACK", "返回"), CN("UP", "上"), CN("DOWN", "下"), CN("OPEN", "打开"));
    break;
  }
  case V_ADV: {
#ifdef DT_S21
    static const char *const labels[A_COUNT] = {CN("Smith Chart", "史密斯图"), CN("R + jX Chart", "R + jX 图"), CN("Coax Test", "同轴测试"), CN("Loss / Gain", "损耗 / 增益"), CN("Filter Check", "滤波器检查"), CN("Choke Check", "扼流圈检查")};
    M.items[A_LOSS].value = M.items[A_FILTER].value = M.items[A_CHOKE].value = CN("PORT 2", "端口 2");
#else
    static const char *const labels[A_COUNT] = {CN("Smith Chart", "史密斯图"), CN("R + jX Chart", "R + jX 图"), CN("Coax Test", "同轴测试")};
#endif
    M.screen = DT_SCR_MENU; M.title = CN("ADVANCED", "高级"); M.numbered = 1;
    M.cal = dt_cal_state();
    for (int i = 0; i < A_COUNT; i++) M.items[i].label = labels[i];
    M.items[A_SMITH].value = M.items[A_RX].value = dt_band >= 0 ? dt_band_label(dt_band) : NULL;
    M.items[A_COAXT].value = "Z0, VF";
    M.n_items = A_COUNT;
    M.note = dt_adv_notes[U.sel < A_COUNT ? U.sel : 0];
    dt_set_keys(CN("MENU", "菜单"), CN("UP", "上"), CN("DOWN", "下"), CN("OPEN", "打开"));
    break;
  }
  case V_CHECK: {
    M.screen = DT_SCR_CHECK; M.title = CN("ANTENNA CHECK", "天线检查");
    M.band = dt_band >= 0 ? dt_band_label(dt_band) : NULL;
    M.cal = dt_cal_state();
    M.uncal = !dt_cal_ok();
    const dt_saved_t *ref = U.cmp_seq ? dt_saved_find(U.cmp_seq) : NULL;
    if (!ref || dt_saved_index(ref) != dt_band) { ref = NULL; U.cmp_seq = 0; }
#ifdef DT_CUSTOM_RANGE
    // A result saved on the custom range belongs to the range it was swept on, not to whatever is typed now
    if (ref && dt_band == DT_BAND_CUSTOM && (ref->f0 != frequency0 || ref->f1 != frequency1)) { ref = NULL; U.cmp_seq = 0; }
#endif
    dt_set_keys(CN("MENU", "菜单"), DT_KEY_DOWN, ref ? CN("CLEAR", "清除") : CN("BAND", "波段"), DT_KEY_UP);
    M.keys[4] = M.uncal ? CN("CAL", "校准") : CN("SAVE", "保存");
    if (ref) {
      static char title[16], lbl[24];          // "COMPARE #65535"
      strcpy(title, CN("COMPARE #", "对比 #")); dt_fmt_uint(title + strlen(title), ref->seq);
      M.title = title;
      strcpy(lbl, CN("was ", "原 ")); dt_saved_text(lbl + strlen(lbl), ref);
      M.ref_curve = ref->curve; M.ref_n = ref->curve_n; M.ref_f0 = ref->f0; M.ref_f1 = ref->f1; M.ref_label = lbl;
    }
    M.f0 = frequency0; M.f1 = frequency1;
    M.target = dt_target_freq ? dt_target_freq : get_sweep_frequency(ST_CENTER);
    M.mode = dt_band >= 0 ? dt_mode_label(dt_mode) : NULL;
    if (dt_band >= 0) { M.band_lo = dt_band_lo(dt_band); M.band_hi = dt_band_hi(dt_band); }
    if (U.have) {
      M.flags = U.res.flags; M.swr = U.res.swr; M.r = U.res.r; M.x = U.res.x;
      M.f_dip = U.res.f_dip; M.bw = U.res.bw_hi - U.res.bw_lo;
      dt_at_freq(M.target, &M.t_swr, &M.t_r, &M.t_x);
      // Stars rate the SWR at the target: that's where you'll operate
      if ((U.res.flags & DTM_VALID) && !(U.res.flags & DTM_OPEN) && !M.uncal && M.cal != 2) M.stars = dt_stars(M.t_swr);   // no stars for rough readings (none or a starter)
      if (M.band_hi > M.band_lo) { M.swr_edge_lo = dt_swr_at_freq(M.band_lo); M.swr_edge_hi = dt_swr_at_freq(M.band_hi); }
      int n = sweep_points < DT_CURVE_MAX ? sweep_points : DT_CURVE_MAX;
      for (int i = 0; i < n; i++) M.curve[i] = dt_swr_point(i * (sweep_points - 1) / (n - 1));
      M.curve_n = n;
    }
    break;
  }
  case V_MULTI: {
    int first = dt_groups[U.multi_group].first;
    M.screen = DT_SCR_LIST; M.title = CN("MULTI-BAND SCAN", "多段扫描");
    for (int i = 0; i < U.multi_n; i++) {
      M.items[i].label = dt_band_label(first + i);
      char *t = dt_multi_txt[i];
      switch (U.multi_state[i]) {
        case 1: {
          if (!(U.multi_swr[i] < 5.0f)) {                  // no usable dip in this band
            M.items[i].value = CN("HIGH", "偏高"); M.items[i].value_warn = 1;
            break;
          }
          char *p = dt_fmt_fixed(t, U.multi_swr[i], 2);
          *p++ = ' '; *p++ = '\x80'; *p++ = ' ';
          dt_fmt_fixed(p, U.multi_f[i] / 1e6f, U.multi_f[i] >= 100000000 ? 2 : 3);
          M.items[i].value = t;
          M.items[i].value_good = U.multi_swr[i] <= 1.5f;
          M.items[i].value_warn = U.multi_swr[i] > 2.0f;
          M.items[i].stars = dt_stars(U.multi_swr[i]);
          break;
        }
        case 2: M.items[i].value = CN("NO CAL", "未校准"); M.items[i].value_warn = 1; break;
        case 3: M.items[i].value = CN("scanning...", "扫描中..."); break;
        default: M.items[i].value = "-"; break;
      }
    }
    M.n_items = U.multi_n;
    M.note = U.multi_busy ? CN("Scanning, one band at a time...", "正在逐段扫描...") :
             CN("Best SWR and its frequency in MHz. Select a band to tune it. GROUP picks HF, VHF/UHF, LoRa or other.", "各波段最佳驻波比及频率 (MHz)。选择波段可调谐。分组选择 HF、VHF/UHF、LoRa 或其他。");
    dt_set_keys(CN("MENU", "菜单"), CN("GROUP", "分组"), CN("SCAN", "扫描"), CN("OPEN", "打开"));
    break;
  }
  case V_GROUPS:
    M.screen = DT_SCR_LIST; M.title = CN("BANDS", "波段");
    for (int i = 0; i < DT_GROUPS; i++) { M.items[i].label = dt_groups[i].name; M.items[i].value = dt_groups[i].span; }
    M.n_items = DT_GROUPS;
    M.note = CN("Pick a group, then a band. Bands without a calibration go straight to the calibration steps.", "先选分组，再选波段。未校准的波段会直接进入校准步骤。");
#ifdef DT_CUSTOM_RANGE
    { static char span[28];                        // "1234.567-1234.567 MHz"
      M.items[DT_GROUPS].label = CN("Custom range", "自定义范围");
      if (dt_custom_hi) {
        char *t = dt_fmt_mhz3(span, dt_custom_lo); *t++ = '\x83'; strcpy(dt_fmt_mhz3(t, dt_custom_hi), " MHz");
        M.items[DT_GROUPS].value = span;
      } else M.items[DT_GROUPS].value = CN("type your own", "自行输入");
      M.n_items = DT_GROUPS + 1;
      M.note = CN("Pick a group, then a band, or type a range of your own. Bands without a calibration go straight to the calibration steps.", "先选分组和波段，或输入自定义范围。未校准的波段会直接进入校准步骤。"); }
#endif
    dt_set_keys(dt_band >= 0 ? CN("BACK", "返回") : CN("MENU", "菜单"), CN("UP", "上"), CN("DOWN", "下"), CN("SELECT", "选择"));
    break;
  case V_BANDS: {
    M.screen = DT_SCR_LIST; M.title = dt_groups[U.group].name;
    int first = dt_groups[U.group].first, n = dt_groups[U.group].count;
    for (int i = 0; i < n && i < DT_LIST_MAX; i++) {
      int slot = dt_band_cal_slot(first + i);
      M.items[i].label = dt_band_label(first + i);
      M.items[i].value = slot >= 0 ? dt_cal_label(slot, first + i) : CN("NO CAL", "未校准");
      M.items[i].value_warn = slot < 0;
    }
    M.n_items = n;
    dt_set_keys(CN("BACK", "返回"), CN("UP", "上"), CN("DOWN", "下"), CN("SELECT", "选择"));
    break;
  }
  case V_CAL_SETUP:
    M.screen = DT_SCR_LIST; M.title = CN("CALIBRATE", "校准"); M.cal = dt_cal_state();
    for (int i = 0; i < DT_CAL_PRESETS; i++) M.items[i].value = dt_cal_ranges[i].span;
    M.items[0].label = CN("HF all bands", "HF 全段"); M.items[1].label = "VHF / UHF"; M.items[2].label = CN("LoRa / 33cm", "LoRa / 33cm");
#ifdef DT_V2
#ifdef DT_F1
    M.items[3].label = CN("1 to 1.3 GHz", "1 至 1.3 GHz");
#else
    M.items[3].label = CN("1 to 3 GHz", "1 至 3 GHz");
#endif
#endif
    M.n_items = DT_CAL_PRESETS;
    if (dt_band >= 0) { M.items[DT_CAL_PRESETS].label = CN("This band only", "仅此波段"); M.items[DT_CAL_PRESETS].value = dt_band_label(dt_band); M.n_items = DT_CAL_PRESETS + 1; }
    M.note = CN("You need the OPEN, SHORT and LOAD from the kit. Takes about a minute, and every band in the range is then ready to measure.", "需要套件中的开路、短路和负载件。约一分钟，范围内所有波段即可测量。");
#ifdef DT_CAL_EVERYTHING
#ifdef DT_V2
    M.items[3].label = CN("1 GHz to 3 GHz", "1 GHz 至 3 GHz");
    M.items[DT_CAL_WIDE].label = CN("1 MHz to 1 GHz (rough)", "1 MHz 至 1 GHz（粗略）");
    if (U.sel == DT_CAL_WIDE)
      M.note = CN("One rough calibration from 1 to 1000 MHz. DipStick uses it only where none of the others reaches, so custom ranges open without calibrating.", "1 至 1000 MHz 的一次粗略校准。仅在其它校准都不覆盖时使用，因此自定义范围无需校准即可打开。");
#else
    M.items[DT_CAL_WIDE].label = CN("Everything", "全部频率");
    if (U.sel == DT_CAL_WIDE)
      M.note = CN("One rough calibration from 1.5 to 1000 MHz. DipStick uses it only where none of the others reaches, so custom ranges open without calibrating.", "1.5 至 1000 MHz 的一次粗略校准。仅在其它校准都不覆盖时使用，因此自定义范围无需校准即可打开。");
#endif
#endif
#ifdef DT_CAL_MANAGE
    // What is already done: a range calibrated on this unit shows in green, and the note says so
    // for the highlighted one. This band only: when the band has a calibration of its own.
    for (int i = 0; i < M.n_items; i++) {
      if (U.cal_armed && i == U.sel) continue;       // this row is asking to replace something: "press again"
      if (dt_cal_row_slot(i) < 0) continue;
      M.items[i].value_good = 1;
      if (U.sel == i)
#ifdef DT_CAL_EVERYTHING
        M.note = i == DT_CAL_WIDE ? CN("Calibrated on this unit. DipStick uses it only where none of the others reaches.", "已在本机校准。仅在其它校准都不覆盖时使用。")
                                  : CN("Calibrated on this unit. Do it again after you change cables or adapters.", "已在本机校准。更换线缆或转接头后请重做。");
#else
        M.note = CN("Calibrated on this unit. Do it again after you change cables or adapters.", "已在本机校准。更换线缆或转接头后请重做。");
#endif
    }
#endif
    if (U.cal_armed) {                             // dt_cal_start(): another band uses the calibration it would replace
      M.items[U.sel].value = CN("press again", "再按一次"); M.items[U.sel].value_warn = 1;
      M.note = dt_cal_warn;
    }
    dt_set_keys(CN("MENU", "菜单"), CN("UP", "上"), CN("DOWN", "下"), CN("START", "开始"));
#ifdef DT_CAL_MANAGE
    if (!U.cal_armed && dt_cal_row_slot(U.sel) >= 0) {   // a calibration to remove: CLEAR, twice
      M.keys[3] = CN("CLEAR", "清除"); M.keys[4] = CN("START", "开始");
      if (U.clr_armed) {
        M.items[U.sel].value = CN("press again", "再按一次"); M.items[U.sel].value_warn = 1; M.items[U.sel].value_good = 0;
        M.note = CN("CLEAR again removes this calibration. What used it then uses the next one that covers it.", "再按清除可移除此校准。原先使用它的波段将改用下一个覆盖它的校准。");
      }
    }
#endif
    break;
  case V_CAL_STEP:
    M.screen = DT_SCR_CAL_STEP; M.cal_name = dt_cal_name;
    M.cal_step = U.cal_step; M.cal_done_mask = U.cal_done; M.cal_warn = U.cal_warn; M.cal_busy = U.cal_busy;
    M.key_wide_last = 1;
#ifdef DT_S21
    if (U.cal_step == 3) {                         // the THRU step: PORT 1 joined to PORT 2
      M.cal_thru = 1;
      // After the three steps it can be skipped. Opened from a PORT 2 screen there is nothing to
      // skip: the way out is one step back, and says so
      dt_set_keys(U.thru_ret ? CN("BACK", "返回") : CN("SKIP", "跳过"), U.cal_busy ? CN("MEASURING", "测量中") : U.cal_warn ? CN("MEASURE AGAIN", "再次测量") : CN("MEASURE", "测量"), NULL, NULL);
      break;
    }
#endif
    if (U.cal_busy)      dt_set_keys(CN("BACK", "返回"), CN("MEASURING", "测量中"), NULL, NULL);
    else if (U.cal_warn == 5) dt_set_keys(CN("BACK", "返回"), CN("REDO OPEN", "重做开路"), NULL, NULL);
    else if (U.cal_warn == 4) dt_set_keys(CN("BACK", "返回"), CN("IGNORE", "忽略"), CN("REDO OPEN", "重做开路"), NULL);
    else if (U.cal_warn) dt_set_keys(CN("BACK", "返回"), CN("IGNORE", "忽略"), CN("MEASURE AGAIN", "再次测量"), NULL);
    else                 dt_set_keys(CN("BACK", "返回"), CN("MEASURE", "测量"), NULL, NULL);
    break;
  case V_CAL_DONE: {
    M.screen = DT_SCR_CAL_DONE; M.title = CN("CALIBRATE", "校准"); M.cal = 1; M.cal_save_bad = U.cal_save_bad;
#ifdef DT_S21
    M.cal_thru = (cal_status & CALSTAT_ET) != 0;
#endif
    M.cal_name = dt_cal_name; M.cal_lo = cal_frequency0; M.cal_hi = cal_frequency1; M.cal_points = cal_sweep_points;
    int first = -1, last = -1;
    for (int b = 0; b < DT_BAND_COUNT && M.cal_band_n < 12; b++)
      if (dt_band_lo(b) >= cal_frequency0 && dt_band_hi(b) <= cal_frequency1) {
        M.cal_band_list[M.cal_band_n++] = dt_band_label(b);
        if (first < 0) first = b;
        last = b;
      }
#ifdef DT_CUSTOM_RANGE
    if (dt_custom_hi && dt_custom_lo >= cal_frequency0 && dt_custom_hi <= cal_frequency1) {   // the typed range is ready too
      if (M.cal_band_n < 12) M.cal_band_list[M.cal_band_n++] = dt_band_label(DT_BAND_CUSTOM);
      if (first < 0) first = last = DT_BAND_CUSTOM;
    }
#endif
    static char span[24];
    if (first >= 0) {
      char *p = span;
      for (const char *s = dt_band_label(first); *s; ) *p++ = *s++;
      if (last != first) { *p++ = ' '; *p++ = '\x83'; *p++ = ' '; for (const char *s = dt_band_label(last); *s; ) *p++ = *s++; }
      *p = 0;
      M.cal_bands = span;
    } else M.cal_bands = "-";
#ifdef DT_CAL_EVERYTHING
    if (U.cal_range == DT_CAL_WIDE) { M.cal_rough = 1; M.cal_band_n = 0; M.cal_bands = CN("any, roughly", "任意，粗略"); }
#endif
    M.key_wide_last = 1;
    dt_set_keys(CN("MENU", "菜单"), CN("REDO", "重做"), CN("ANTENNA CHECK", "天线检查"), NULL);
    break;
  }
  case V_SETTINGS: {
    static char bright[8];
    char *p = dt_fmt_uint(bright, config._brightness); p[0] = '%'; p[1] = 0;
    M.screen = DT_SCR_LIST; M.title = CN("SETTINGS", "设置");
    M.items[S_THEME].label = CN("Theme", "主题");               M.items[S_THEME].value = dt_themes[M.theme].name;
    M.items[S_BRIGHT].label = CN("Brightness", "亮度");         M.items[S_BRIGHT].value = bright;
#if defined(DT_V2) && DT_SMALL
    // The 2.8" V2_2's panel is not turned: the default rotation is upright
    M.items[S_SCREEN].label = CN("Screen", "屏幕");             M.items[S_SCREEN].value = (DT_CFG_FLAGS & DT_FLAG_ROT_ALT) ? CN("Flipped", "翻转") : CN("Normal", "正常");
#elif defined(DT_V2) && !defined(DT_FV2_DIMMER)
    // The SAA-2N's panel sits the other way round from the H4's: its upright
    // view is the alternative rotation, which the V2 host sets as its default
    M.items[S_SCREEN].label = CN("Screen", "屏幕");             M.items[S_SCREEN].value = (DT_CFG_FLAGS & DT_FLAG_ROT_ALT) ? CN("Normal", "正常") : CN("Flipped", "翻转");
#else
    M.items[S_SCREEN].label = CN("Screen", "屏幕");             M.items[S_SCREEN].value = (DT_CFG_FLAGS & DT_FLAG_ROT_ALT) ? CN("Flipped", "翻转") : CN("Ports on top", "端口朝上");
#endif
    M.items[S_JOG].label = CN("Jog direction", "旋钮方向");         M.items[S_JOG].value = (DT_CFG_FLAGS & DT_FLAG_JOG_REV) ? CN("Reversed", "反向") : CN("Normal", "正常");
#ifdef DT_FV2
    M.items[S_TOUCH].label = CN("Touch calibration", "触摸校准");   M.items[S_TOUCH].value = CN("3 crosses", "3 个十字");
#else
    M.items[S_TOUCH].label = CN("Touch calibration", "触摸校准");   M.items[S_TOUCH].value = CN("landscape", "横向");
#endif
    M.items[S_BACKUP].label = CN("Back up to SD", "备份到 SD");       M.items[S_BACKUP].value = U.sel == S_BACKUP && U.sd_msg ? U.sd_msg : CN("calibrations", "校准数据");
    M.items[S_RESTORE].label = CN("Restore from SD", "从 SD 恢复");    M.items[S_RESTORE].value = U.sd_armed ? CN("press again", "再按一次") :
                                                     U.sel == S_RESTORE && U.sd_msg ? U.sd_msg : CN("replaces slots", "覆盖校准槽");
    M.items[S_RESTORE].value_warn = U.sd_armed;
    M.items[S_REF].label = CN("Reference", "参考阻抗");             M.items[S_REF].value = (DT_CFG_FLAGS & DT_FLAG_Z75) ? "75 " OHM : "50 " OHM;
    M.items[S_ITU].label = CN("ITU region", "ITU 区域");            M.items[S_ITU].value = dt_itu_label(dt_itu);
    { static const char *const gen[3] = {"Si5351", "MS5351", "SWC5351"};
      M.items[S_GEN].label = CN("Generator chip", "发生器芯片");      M.items[S_GEN].value = gen[config._band_mode < 3 ? config._band_mode : 0]; }
    M.items[S_DFU].label = CN("Firmware update", "固件更新");       M.items[S_DFU].value = U.dfu_armed ? CN("press again", "再按一次") : CN("DFU mode", "DFU 模式");
    M.items[S_DFU].value_warn = U.dfu_armed;
    M.items[S_ABOUT].label = CN("About", "关于");
    M.n_items = S_COUNT;
    M.note = U.sel == S_BACKUP || U.sel == S_RESTORE
           ? CN("Calibrations go to the card's DIPSTICK folder, one file per slot. Restore puts them back.", "校准会保存到卡的 DIPSTICK 文件夹，每槽一个文件。恢复会放回原处。")
           : U.sel == S_GEN ? CN("Must match the H4's oscillator chip (most new ones are MS5351). Wrong = bad readings above 300 MHz.", "必须匹配 H4 的振荡器芯片（多数新款为 MS5351）。选错会导致 300 MHz 以上读数错误。")
           : U.sel == S_DFU ? CN("Press twice: the screen goes dark, ready for a new firmware over USB. Switch off and on to cancel.", "按两次：屏幕变黑，等待通过 USB 更新固件。关机再开机可取消。")
           : U.sel == S_REF ? "75 " OHM CN(" for TV coax and 75 ", " 用于电视同轴和 75 ") OHM CN(" antennas. Calibrate with the usual 50 ", " 天线。用常规 50 ") OHM CN(" LOAD.", " 负载校准。")
           : U.sel == S_ITU ? CN("IARU Region 1 Europe/Africa, 2 Americas, 3 Asia-Pacific. Sets Antenna Check MODE targets and band edges.", "IARU 区域 1 欧洲/非洲，2 美洲，3 亚太。设定天线检查的模式目标和波段边界。")
           : U.sel == S_TOUCH ? CN("Use the stylus or a fingernail, not a fingertip. A fingertip gives a rough calibration, and taps then land a little off.", "请用触笔或指甲，不要用指腹。指腹校准粗略，点击也会略偏。")
#if defined(DT_FV2_DIMMER)
           : CN("CHANGE steps through each setting. Screen turns it upside down; Jog swaps left and right keys.", "切换键轮换各项设置。屏幕会上下翻转；旋钮方向会交换左右键。");
#elif defined(DT_FV2)
           : CN("CHANGE steps through each setting. Jog direction swaps what the left and right keys do.", "切换键轮换各项设置。旋钮方向会交换左右键的功能。");
#elif defined(DT_V2)
           : CN("CHANGE steps through each setting. Screen: change it if the picture is upside down.", "切换键轮换各项设置。屏幕：图像颠倒时更改。");
#else
           : CN("CHANGE steps through each setting. Screen: pick Flipped if the picture is upside down with the ports on top.", "切换键轮换各项设置。屏幕：端口朝上时图像颠倒请选翻转。");
#endif
    dt_set_keys(CN("MENU", "菜单"), CN("UP", "上"), CN("DOWN", "下"), CN("CHANGE", "切换"));
    break;
  }
#ifdef DT_PC_MODE
  case V_PC:
    M.screen = DT_SCR_PC; M.title = CN("PC", "电脑");
    M.pc_cmd = dt_pc.cmd; M.pc_sweeps = dt_pc.sweeps;
    dt_set_keys(NULL, NULL, NULL, NULL);
    break;
#endif
  case V_ABOUT:
    M.screen = DT_SCR_ABOUT; M.title = CN("ABOUT", "关于");
    M.stamp = U.about_taps >= 5;                     // easter egg: tap the About screen 5 times
#if defined(DT_FV2)
    M.version = dt_fv2_about[0] ? dt_fv2_about : DT_VERSION " \x80 " DT_FV2_NAME DT_FV2_VERSION;
#elif defined(DT_V2)
#if DT_SMALL
    M.version = DT_VERSION " \x80 V2_2 2.8\" port";
#else
    M.version = DT_VERSION " \x80 V2_2 / SAA-2N port";
#endif
#else
    M.version = DT_VERSION " \x80 NanoVNA-D 1.2.52";
#ifdef DT_BUILD_DAY
    M.build = DT_BUILD_DAY " " DT_BUILD_HM;            // the Makefile's build number as a time, in UTC
#endif
#endif
    dt_set_keys(CN("BACK", "返回"), NULL, NULL, NULL);
    break;
  case V_TUNE:
    M.screen = DT_SCR_TUNE; M.title = CN("TUNE", "调谐");
    M.cal = dt_slot_state(U.tune_cal);             // STARTER when the slot in use is one
    M.uncal = U.tune_cal < 0;
    for (int b = 0; b < DT_BAND_COUNT; b++)
      if (U.tune_f >= dt_band_lo(b) && U.tune_f <= dt_band_hi(b)) { M.band = dt_band_label(b); break; }
    M.tune_f = U.tune_f; M.tune_step = dt_tune_steps[U.tune_step];
    if (U.tune_have) {
      M.flags = DTM_VALID | (U.tune_swr > 50.0f || U.tune_swr != U.tune_swr ? DTM_OPEN : 0);
      M.swr = U.tune_swr; M.r = U.tune_r; M.x = U.tune_x;
      M.tune_best = U.tune_best;
      if (!(M.flags & DTM_OPEN) && !M.uncal && M.cal != 2) M.stars = dt_stars(U.tune_swr);
    }
    dt_set_keys(CN("MENU", "菜单"), CN("STEP", "步进"), "\x81", "+");
    M.keys[4] = CN("FREQ", "频率");
    break;
  case V_CHART: {
    static const char *const titles[DT_CHART_COUNT] = {CN("SWR CHART", "驻波比图"), CN("SMITH CHART", "史密斯图"), CN("R + jX CHART", "R + jX 图")};
#ifdef DT_S21
    M.screen = DT_SCR_CHART; M.title = U.chart < DT_CHART_COUNT ? titles[U.chart] : CN("LOSS / GAIN", "损耗 / 增益");
#else
    M.screen = DT_SCR_CHART; M.title = titles[U.chart];
#endif
    M.chart = U.chart;
    M.band = dt_band >= 0 ? dt_band_label(dt_band) : NULL;
    M.cal = dt_cal_state();
    M.f0 = frequency0; M.f1 = frequency1;
    if (dt_band >= 0) { M.band_lo = dt_band_lo(dt_band); M.band_hi = dt_band_hi(dt_band); }
#ifdef DT_S21
    if (U.chart == DT_CHART_LOSS) {                // what gets from PORT 1 to PORT 2, in dB
      M.s21_need = U.s21_need;
      if (U.s21_need) {
        M.cal = -1;
        if (U.s21_need == 1) M.s21_cal = dt_slot_name(dt_s21_cal(0));
        dt_set_keys(CN("BACK", "返回"), U.s21_need == 1 ? CN("THRU", "直通") : CN("CAL", "校准"), NULL, NULL);
        break;
      }
      if (U.have && sweep_points >= 2) {
        int n = DT_CHART_MAX, best = 0;
        for (int i = 0; i < n; i++) {
          M.ca[i] = dt_s21_db(i * (sweep_points - 1) / (n - 1));
          if (M.ca[i] > M.ca[best]) best = i;
        }
        M.chart_n = n;
        if (!U.mk_set) {                           // until moved, the marker sits on the middle of the band
          freq_t c = M.band_lo / 2 + M.band_hi / 2;
          freq_t span = frequency1 - frequency0;   // (the nearest sample: a wide sweep's are far apart)
          U.mk = c <= frequency0 ? 0 : c >= frequency1 ? n - 1 : (uint8_t)(((uint64_t)(c - frequency0) * (unsigned)(n - 1) + span / 2) / span);
        }
        if (U.mk >= n) U.mk = n - 1;
        M.mk = U.mk;
        M.loss_mk = M.ca[U.mk]; M.mk_f = getFrequency(U.mk * (sweep_points - 1) / (n - 1));
        M.loss_pk = M.ca[best]; M.loss_pk_f = getFrequency(best * (sweep_points - 1) / (n - 1));
      }
      M.note = CN("Jog moves the marker. Push: the band, or wide", "旋钮移动标记。按下：切换波段或宽带");
      dt_set_keys(CN("BACK", "返回"), DT_KEY_DOWN, DT_KEY_UP, CN("FILTER", "滤波"));
#ifdef DT_CUSTOM_RANGE
      if (dt_band == DT_BAND_CUSTOM) { M.note = CN("Jog moves the marker", "旋钮移动标记"); break; }   // swept as typed: no wide view
#endif
      M.keys[4] = U.s21_wide ? CN("BAND", "波段") : CN("WIDE", "宽带");
      break;
    }
#endif
    if (U.have && sweep_points >= 2) {
      int n = DT_CHART_MAX, best = 0;
      float bs = INFINITY;
      for (int i = 0; i < n; i++) {
        int k = i * (sweep_points - 1) / (n - 1);
        float gr, gi, r, x;
        dt_point(k, &gr, &gi, &r, &x);
        float s = dt_swr_point(k);
        if (s < bs) { bs = s; best = i; }
        if (U.chart == DT_CHART_SWR)        { M.ca[i] = s; M.cb[i] = 0; }
        else if (U.chart == DT_CHART_SMITH) { M.ca[i] = gr; M.cb[i] = gi; }
        else                                { M.ca[i] = r; M.cb[i] = x; }
      }
      M.chart_n = n;
      if (!U.mk_set) U.mk = best;                  // until moved, the marker follows the dip
      if (U.mk >= n) U.mk = n - 1;
      M.mk = U.mk;
      int k = U.mk * (sweep_points - 1) / (n - 1);
      float gr, gi;
      dt_point(k, &gr, &gi, &M.r, &M.x);
      M.swr = dt_swr_point(k);
      M.mk_f = getFrequency(k);
#ifdef DT_RES_MARK
      if (U.chart != DT_CHART_SWR) dt_res_find(k);
#endif
    }
    M.note = !M.cal ? CN("NO CAL: readings are rough", "未校准：读数粗略") : CN("Jog moves the marker. Push: next chart", "旋钮移动标记。按下：下一图表");
    dt_set_keys(U.chart_adv ? CN("BACK", "返回") : CN("MENU", "菜单"), DT_KEY_DOWN, DT_KEY_UP, CN("CHART", "图表"));
    break;
  }
#ifdef DT_S21
  case V_FILTER: {
    M.screen = DT_SCR_FILTER; M.title = CN("FILTER CHECK", "滤波器检查");
    M.band = dt_band_label(dt_band);
    M.s21_need = U.s21_need;
    if (U.s21_need) {
      if (U.s21_need == 1) M.s21_cal = dt_slot_name(dt_s21_cal(0));
      dt_set_keys(CN("BACK", "返回"), U.s21_need == 1 ? CN("THRU", "直通") : CN("CAL", "校准"), NULL, NULL);
      break;
    }
    M.fl_busy = U.fl_busy; M.fl_state = U.fl_state;
    M.fl_type = U.fl.type; M.fl_inside = U.fl_inside;
    M.fl_loss = U.fl_loss; M.fl_lo = U.fl.f_lo; M.fl_hi = U.fl.f_hi;
    M.fl_peak = U.fl.type == DT_FILT_NOTCH ? U.fl.notch_db : U.fl.peak_db;
    M.fl_f = U.fl.type == DT_FILT_NOTCH ? U.fl.f_notch : U.fl.f_peak;
    M.band_lo = dt_band_lo(dt_band); M.band_hi = dt_band_hi(dt_band);
    freq_t c = M.band_lo / 2 + M.band_hi / 2;
    for (int k = 0; k < 3; k++) {                  // "80m  3.575 MHz": the band that frequency is in, if any
      freq_t f = k ? c * (freq_t)(k + 1) : c / 2;
      char *t = dt_multi_txt[k];
      M.fl_blk[k] = U.fl_blk[k];
      for (int b = 0; b < DT_BAND_COUNT; b++)
        if (f >= dt_band_lo(b) && f <= dt_band_hi(b)) { t = dt_cat(dt_cat(t, dt_band_label(b)), "  "); break; }
      dt_fmt_freq(t, f);
      M.fl_blk_name[k] = dt_multi_txt[k];
    }
    if (U.fl_busy) dt_set_keys(CN("BACK", "返回"), CN("MEASURING", "测量中"), NULL, NULL);
    else           dt_set_keys(CN("BACK", "返回"), CN("CHART", "图表"), CN("MEASURE", "测量"), NULL);
    break;
  }
  case V_CHOKE: {
#ifdef DT_CJK
    static char note[256];
#else
    static char note[64];
#endif
    M.screen = DT_SCR_MENU; M.title = CN("CHOKE CHECK", "扼流圈检查");
    M.s21_need = U.s21_need = dt_s21_need();      // for the highlighted row's group
    for (int i = 0; i < U.multi_n; i++) {
      M.items[i].label = dt_band_label(DT_CHOKE_FIRST + i);
      M.items[i].value = "-";
      if (U.multi_state[i] != 1) continue;
      float db = U.multi_swr[i];
      char *t = dt_multi_txt[i];
      if (db < -60.0f) { *t++ = '<'; db = -60.0f; }             // under what the H4 can tell from nothing
      if (db < 0) { *t++ = '\x81'; db = -db; } else *t++ = '+';
      dt_cat(dt_fmt_fixed(t, db, 0), " dB");
      M.items[i].value = dt_multi_txt[i];
      db = U.multi_swr[i];
      if (db < 0) db = -(float)(int)(0.5f - db);                  // rated by the dB as shown, so "-30 dB" counts as 30
      M.items[i].stars = db <= -33 ? 5 : db <= -30 ? 4 : db <= -25 ? 3 : db <= -20 ? 2 : db <= -10 ? 1 : 0;
      M.items[i].value_good = db <= -30;                          // good: green
      M.items[i].value_warn = db > -20 ? 3 : db > -30 ? 2 : 4;    // 4 good: green, 2 okay: yellow, 3 not effective: red (build_list)
#ifdef DT_CHOKE_JIG
      // A row the leads upset is not rated, and does not show a number that could pass for a rating
      if (U.ck_bad >> i & 1) { M.items[i].value = CN("leads?", "引线？"); M.items[i].stars = 0; M.items[i].value_good = 0; M.items[i].value_warn = 5; }
#endif
    }
    M.n_items = U.multi_n;
    M.note = CN("Connect the choke between PORT 1 and PORT 2, then press MEASURE. Tap the title for how.", "将扼流圈接在端口 1 与 2 之间，然后按测量。点标题查看方法。");
    if (U.multi_busy) M.note = CN("Measuring...", "测量中...");
    else if (U.s21_need == 1) {
      dt_cat(dt_cat(dt_cat(note, CN("Needs the THRU step in ", "需要直通步骤，范围 ")), dt_slot_name(dt_s21_cal(0))), CN(". Press THRU.", "。请按直通。"));
      M.note = note;
    } else if (U.s21_need) {
      dt_cat(dt_cat(dt_cat(note, CN("Calibrate ", "请先校准 ")), dt_cal_ranges[U.sel >= DT_CHOKE_HF].name), CN(" first. Press CAL.", "。请按校准。"));
      M.note = note;
    }
#ifdef DT_CHOKE_JIG
    else if (U.ck_step) M.note = U.ck_err == 1 ? CN("The leads did not read as joined. Clip them together, or shorten them, then MEASURE.", "引线未读作并接。请夹在一起或缩短，再测量。")
                               : U.ck_err      ? CN("The leads still read as joined. Part them, then press MEASURE.", "引线仍读作并接。请分开，再按测量。")
                               : U.ck_step == 1 ? CN("6m and 2m, step 1 of 2: clip the two leads together, no choke, then press MEASURE.", "6m 和 2m，第 1/2 步：两根引线并夹，不接扼流圈，再按测量。")
                                                : CN("Step 2 of 2: part the leads as far as the choke's ends, then press MEASURE.", "第 2/2 步：将引线分开至扼流圈两端距离，再按测量。");
    else if (U.sel < U.multi_n && (U.ck_bad >> U.sel & 1)) {
      dt_cat(dt_cat(note, dt_band_label(DT_CHOKE_FIRST + U.sel)), CN(": the leads upset this. Shorten them, or BACK and redo.", "：引线影响测量。请缩短引线，或返回重测。"));
      M.note = note;
    }
    else if (U.sel >= DT_CHOKE_HF && U.sel < U.multi_n && !U.ck_done)
      M.note = U.multi_state[U.sel] == 1 ? CN("The leads are still in this reading. Press MEASURE on this row to take them out.", "引线仍计入此读数。按此行的测量将其排除。")
                                         : CN("6m and 2m: MEASURE on this row reads the leads first, in two steps.", "6m 和 2m：按此行的测量会先分两步读引线。");
    else if (U.sel >= DT_CHOKE_HF && U.sel < U.multi_n && U.multi_state[U.sel] != 1)
      M.note = CN("Leads read. Now put the choke between them and press MEASURE.", "引线已读。现在把扼流圈接在引线间并按测量。");
#endif
    else if (U.sel < U.multi_n && U.multi_state[U.sel] == 1) {   // "20m: about 6.2 k ohm. 30 dB or more is a good choke."
      char *t = dt_cat(dt_cat(note, dt_band_label(DT_CHOKE_FIRST + U.sel)), CN(": about ", "：约 "));
      freq_t z = U.multi_f[U.sel];
      if (z >= 1000) t = dt_cat(dt_fmt_fixed(t, (float)z / 1000.0f, z >= 10000 ? 0 : 1), " k" OHM);
      else t = dt_cat(dt_fmt_uint(t, z), " " OHM);
      dt_cat(t, CN(". 30 dB or more is good.", "。30 dB 以上为良好。"));
      M.note = note;
    }
    dt_set_keys(CN("BACK", "返回"), CN("UP", "上"), CN("DOWN", "下"), !U.s21_need ? CN("MEASURE", "测量") : U.s21_need == 1 ? CN("THRU", "直通") : CN("CAL", "校准"));
#ifdef DT_CHOKE_JIG
    if (U.ck_step && !U.s21_need) dt_set_keys(CN("BACK", "返回"), CN("MEASURE", "测量"), NULL, NULL);
#endif
    break;
  }
#endif
  case V_CABLE: {
    // The list previews length from the highlighted cable. Otherwise a saved
    // custom velocity factor wins over the named coax.
    int ci = U.cab_pick ? U.cab_pick_sel : DT_COAX_IDX;
    if (ci < 0 || ci >= DT_COAX_COUNT) ci = 0;
    float vf = dt_coax[ci].vf;
    const char *cname = dt_coax[ci].name;
    if (!U.cab_pick && !U.vf_edit && dt_vf_on()) { vf = dt_vf_hh() / 100.0f; cname = CN("Custom", "自定义"); }
    M.screen = DT_SCR_CABLE; M.title = U.vf_edit ? CN("CUSTOM VF", "自定义 VF") : CN("CABLE CHECK", "电缆检测");
    { int cs = dt_cal_slot_for(3000000, 28000000);   // the HF calibration Cable Check measures with
      M.cal = dt_slot_state(cs >= 0 ? cs : dt_any_cal_slot()); }
    M.cab_busy = U.cab_busy; M.cab_nocal = U.cab_nocal;
    M.cab_flags = U.cab.flags;
    M.cab_len = DT_C_MPS * vf * U.cab.delay / 2;
    M.cab_vf = vf; M.cab_coax = cname;
    M.cab_feet = !(DT_CFG_FLAGS & DT_FLAG_METRES);
    M.cab_loss_hf = U.cab_loss_hf; M.cab_loss_vhf = U.cab_loss_vhf;
    if (U.cab_band >= 0 && U.cab_loss_band >= 0) {
      M.cab_band = dt_band_label(U.cab_band); M.cab_loss_band = U.cab_loss_band;
      M.cab_band_hf = dt_band_hi(U.cab_band) < 45000000;
    }
    M.coax_open = U.cab_pick && !U.vf_edit;
    M.coax_n = DT_COAX_COUNT < DT_COAX_LIST_MAX ? DT_COAX_COUNT : DT_COAX_LIST_MAX;
    M.coax_sel = ci;
    for (int i = 0; i < M.coax_n; i++) { M.coax_name[i] = dt_coax[i].name; M.coax_vf[i] = dt_coax[i].vf; }
    M.vf_edit = U.vf_edit; M.vf_n = U.vf_n; M.vf_d0 = U.vf_d0; M.vf_d1 = U.vf_d1;
    M.vf_key = U.vf_key; M.vf_err = U.vf_err;
    if (U.vf_edit)       dt_set_keys(CN("CANCEL", "取消"), CN("OK", "确定"), NULL, NULL);
    else if (U.cab_pick) dt_set_keys(CN("CANCEL", "取消"), CN("CUSTOM", "自定义"), CN("SELECT", "选择"), NULL);
    else                 dt_set_keys(CN("MENU", "菜单"), CN("COAX", "同轴"), M.cab_feet ? CN("M", "米") : CN("FT", "英尺"), CN("TABLE", "表格"));
    if (!U.cab_pick && !U.vf_edit) M.keys[4] = CN("MEASURE", "测量");
    M.key_wide_last = 1;
    break;
  }
  case V_COAXT: {
    static char len[12], stepv[12];
    bool feet = !(DT_CFG_FLAGS & DT_FLAG_METRES);
    M.screen = DT_SCR_COAXT; M.title = CN("COAX TEST", "同轴测试");
    M.cx_step = U.cx_step; M.cx_busy = U.cx_busy;
    M.cx_unit = feet ? "ft" : "m";
    if (U.cx_len10) { dt_fmt_fixed(len, U.cx_len10 / 10.0f, 1); M.cx_len = len; }
    { static const char *const st[3] = {"0.1", "1", "10"}; char *p = dt_cat(stepv, st[U.cx_lstep % 3]); p = dt_cat(p, " "); dt_cat(p, M.cx_unit); M.cx_stepv = stepv; }
    static const char *const msgs[] = {NULL,
      CN("No reading: calibrate HF all bands first (and VHF/UHF for short cables).", "无读数：请先校准 HF 全段（短电缆还需 VHF/UHF）。"),
      CN("Most of the signal is soaked up at the far end: take the antenna or load off.", "信号大多被末端吸收：请取下天线或负载。"),
      CN("Too long for this sweep to measure.", "超出此扫描可测长度。"),
      CN("The far end doesn't read as a short. Check the short and press MEASURE again.", "末端未读作短路。检查短路后重新测量。"),
      CN("The far end reads as a short. Open it (if it is open, the cable has a fault) and press MEASURE again.", "末端读作短路。请开路（若已开路则电缆有故障）后重新测量。")};
    M.cx_msg = U.cx_err < 6 ? msgs[U.cx_err] : NULL;
    M.cx_z0 = U.cx_z0; M.cx_delay = U.cx.delay / 2;
    float lm = dt_cx_len_m();
    M.cx_vf = lm > 0 && U.cx.delay > 0 ? 2.0f * lm / (DT_C_MPS * U.cx.delay) : 0;
    if (U.cx_step == 0)      { dt_set_keys(CN("BACK", "返回"), CN("STEP", "步进"), "\x81", "+"); M.keys[4] = CN("NEXT", "下一步"); }
    else if (U.cx_step < 3)  { dt_set_keys(CN("BACK", "返回"), CN("MEASURE", "测量"), NULL, NULL); M.key_wide_last = 1; }
    else if (dt_cx_vf_ok())  dt_set_keys(CN("BACK", "返回"), feet ? CN("M", "米") : CN("FT", "英尺"), CN("AGAIN", "重测"), CN("USE VF", "采用 VF"));
    else                     dt_set_keys(CN("BACK", "返回"), feet ? CN("M", "米") : CN("FT", "英尺"), CN("AGAIN", "重测"), NULL);
    break;
  }
  case V_CABLE_TBL: {
    static char txt[DT_LOSS_TBL][32];
    float vf_now = dt_vf_on() ? dt_vf_hh() / 100.0f : dt_coax[DT_COAX_IDX].vf;
    float len = DT_C_MPS * vf_now * U.cab.delay / 2;
    bool feet = !(DT_CFG_FLAGS & DT_FLAG_METRES);
    bool ok = (U.cab.flags & DT_CABLE_VALID) && !(U.cab.flags & DT_CABLE_LOADED) && !(U.cab.flags & DT_CABLE_ALIAS) && len > 0.5f;
    M.screen = DT_SCR_LIST; M.title = CN("CABLE LOSS", "电缆损耗");
    for (int i = 0; i < DT_LOSS_TBL; i++) {
      M.items[i].label = dt_loss_tbl[i].name;
      if (U.cab_tbl[i] < 0 || !U.cab.flags || (U.cab.flags & DT_CABLE_LOADED)) { M.items[i].value = "-"; continue; }
      char *p = dt_fmt_fixed(txt[i], U.cab_tbl[i], 2); p = dt_cat(p, " dB");
      if (ok) {                                    // per 100 ft / 100 m, from the measured length
        float per = U.cab_tbl[i] * 100.0f / (feet ? len * 3.28084f : len);
        p = dt_cat(p, "  " MDOT "  "); p = dt_fmt_fixed(p, per, per < 10 ? 2 : 1); dt_cat(p, feet ? "/100ft" : "/100m");
      }
      M.items[i].value = txt[i];
      M.items[i].value_warn = U.cab_tbl[i] > 3.0f;   // half the power gone
    }
    M.n_items = DT_LOSS_TBL;
    M.sel = 0xFF;                                  // nothing to select
    dt_set_keys(CN("BACK", "返回"), NULL, NULL, NULL);
    break;
  }
  case V_KEYPAD:
    M.screen = DT_SCR_KEYPAD; M.title = U.kp_target ? CN("ENTER TARGET", "输入目标") : CN("ENTER FREQUENCY", "输入频率");
    M.kp_text = U.kp;
    M.kp_err = U.kp_err;
    if (U.kp_target) dt_set_keys(CN("BACK", "返回"), CN("RESET", "重置"), "kHz", "MHz");      // RESET: the target back to the MODE's frequency
    else             dt_set_keys(CN("BACK", "返回"), "kHz", "MHz", NULL);
#ifdef DT_CUSTOM_RANGE
    if (U.kp_target >= 2) {                        // Custom range: its start or its end
      M.title = U.kp_target == 2 ? CN("ENTER START", "输入起点") : CN("ENTER END", "输入终点");
      dt_set_keys(CN("BACK", "返回"), "kHz", "MHz", NULL);
    }
#endif
    break;
#ifdef DT_CUSTOM_RANGE
  case V_CUSTOM: {
    char *lo = dt_multi_txt[0], *hi = dt_multi_txt[1];   // "1234.567 MHz" each (the list screens' text rows, free here)
    static const char *const notes[] = {
      CN("Type where the sweep starts and where it ends. The range then works like a band: Antenna Check, the charts and This band only.", "输入扫描起点和终点。该范围随后如同波段：天线检查、图表和仅此波段均可用。"),
      CN("Type a start and an end first.", "请先输入起点和终点。"),
      CN("The end has to be above the start.", "终点必须高于起点。"),
      CN("Too narrow: a range has to be 10 kHz or more.", "范围过窄：至少 10 kHz。"),
    };
    M.screen = DT_SCR_LIST; M.title = CN("CUSTOM RANGE", "自定义范围");
    M.items[0].label = CN("Start", "起点"); M.items[1].label = CN("End", "终点"); M.items[2].label = CN("Use this range", "使用此范围");
    if (U.cu_lo) { strcpy(dt_fmt_mhz3(lo, U.cu_lo), " MHz"); M.items[0].value = lo; } else M.items[0].value = CN("not set", "未设置");
    if (U.cu_hi) { strcpy(dt_fmt_mhz3(hi, U.cu_hi), " MHz"); M.items[1].value = hi; } else M.items[1].value = CN("not set", "未设置");
    // What the range will be measured with, as the band lists say it: a calibration's name, or NO CAL
    // (Use this range then opens Calibrate). Nothing while the range is not a range yet.
    if (U.cu_err) { M.items[2].value = CN("check the range", "范围有误"); M.items[2].value_warn = 1; }
    else if (U.cu_lo && U.cu_hi > U.cu_lo) {
      int sl = dt_cal_slot_for(U.cu_lo, U.cu_hi);
      const properties_t *p = sl >= 0 ? get_properties(sl) : NULL;
      M.items[2].value = !p ? CN("NO CAL", "未校准") : dt_slot_name(sl);
      if (p && !p->_reserved && p->_cal_frequency0 == U.cu_lo && p->_cal_frequency1 == U.cu_hi && M.items[2].value[0] == 'S' && M.items[2].value[1] == 'L')
        M.items[2].value = CN("BAND ONLY", "仅本段");            // its own calibration, made with This band only
      M.items[2].value_warn = sl < 0;
    }
    M.n_items = 3;
    M.note = notes[U.cu_err < 4 ? U.cu_err : 0];
    dt_set_keys(CN("BACK", "返回"), CN("UP", "上"), CN("DOWN", "下"), CN("SELECT", "选择"));
    break;
  }
#endif
  case V_SAVED: {
    static char lbl[DT_SAVED_MAX][20];      // "#65535  GMRS/FRS": 16 and the end
    int n = dt_saved_count();
    M.screen = DT_SCR_LIST; M.title = CN("SAVED RESULTS", "已存结果");
    for (int i = 0; i < n; i++) {
      const dt_saved_t *r = &DT_SAVED_AREA[i];
      char *p = lbl[i]; *p++ = '#'; p = dt_fmt_uint(p, r->seq); *p++ = ' '; *p++ = ' ';
      strcpy(p, dt_band_label(dt_saved_index(r)));
      M.items[i].label = lbl[i];
      dt_saved_text(dt_multi_txt[i], r);
      M.items[i].value = dt_multi_txt[i];
      M.items[i].stars = dt_stars(r->swr100 / 100.0f);
      M.items[i].value_good = r->swr100 <= 150;
      M.items[i].value_warn = r->swr100 > 200;
    }
    M.n_items = n;
    M.note = n ? CN("COMPARE lays the saved curve under a live sweep of the same band. The newest 10 are kept.", "对比会把已存曲线叠在同波段实时扫描下。仅保留最新 10 条。")
               : CN("Nothing saved yet. In Antenna Check, press SAVE to keep a result to compare against later.", "尚未保存。在天线检查中按保存可保留结果，供以后对比。");
    M.key_wide_last = 1;
    // Armed: "CONFIRM", not "DELETE?": the key font (dt_font_bodyb) has no '?', which vanished
    if (n) dt_set_keys(CN("MENU", "菜单"), U.del_armed ? CN("CONFIRM", "确认") : CN("DELETE", "删除"), CN("COMPARE", "对比"), NULL);
    else   dt_set_keys(CN("MENU", "菜单"), NULL, NULL, NULL);
    break;
  }
  }
}

//------------------------------------------------------------------------------
// Drawing
//------------------------------------------------------------------------------
#ifdef DT_DEBUG
static uint16_t dt_dbg_renders, dt_dbg_flushes, dt_dbg_sweeps, dt_dbg_trace = 3;   // step-log the first 3 renders
#define DT_STEP(...) do { if (dt_dbg_trace) DT_LOG(__VA_ARGS__); } while (0)
#else
#define DT_STEP(...) do {} while (0)
#endif

static void dt_flush(int y, int h, const uint16_t *buf) {
  (void)buf;                       // buf is spi_buffer, which lcd_bulk sends
#ifdef DT_DEBUG
  if (dt_dbg_trace && y == 0) DT_LOG(" flush y0 h%d", h);
  dt_dbg_flushes++;
#endif
  lcd_bulk(0, y, DT_DW, h);   // real pixels (the same as DT_W on the H4)
}

// The H4's chip has 8 KB more RAM at 0x10000000 (CCM). Only the processor can reach it, not DMA:
// the display list fits, because it is drawn into spi_buffer and DMA sends that. Cleared at start-up.
// Never put a buffer there that the screen, SD card, ADC or audio codec DMA reads or writes.
#if defined(STM32F303xC) && !defined(DT_V2)
#define DT_CCM __attribute__((section(".ram4_clear")))
#else
#define DT_CCM
#endif
static void dt_render(void) {
  // DipStick's own drawing memory. (It used to borrow the classic plot's
  // trace_index, but that shrinks with the point count: about 4 KB at 201.)
  // 8020 bytes on the H4; a 64-bit host (the simulator) has bigger primitives
  // (pointers), so it gets the same room for points and text
#ifdef DT_CJK
  static uint32_t DT_CCM dt_gfx_mem[(8020 + 2048 + (sizeof(void *) - 4) * 2 * 150) / 4];
#else
  static uint32_t DT_CCM dt_gfx_mem[(8020 + (sizeof(void *) - 4) * 2 * 150) / 4];
#endif
  DT_STEP("render v%d", U.view);
  dt_gfx_set_memory(dt_gfx_mem, sizeof dt_gfx_mem);
  dt_build_model();
  DT_STEP(" model ok scr%d stars%d", M.screen, M.stars);
  dt_screen_build(&M);
  DT_STEP(" built %d prims ovf%d", dt_gfx_prim_count(), dt_gfx_overflow());
  dt_gfx_render(0, DT_H, spi_buffer, SPI_BUFFER_SIZE, dt_flush);
  DT_STEP(" rendered");
#ifdef DT_DEBUG
  dt_dbg_renders++;
  if (dt_dbg_trace) dt_dbg_trace--;
#endif
  U.dirty = false;
}

bool dt_ui_draw(uint16_t redraw) {
#ifdef DT_DEBUG
  { static systime_t last; systime_t now = chVTGetSystemTimeX();
    if (redraw & REDRAW_PLOT) dt_dbg_sweeps++;
    if (now - last > MS2ST(30000)) { last = now;
      DT_LOG("alive act%d v%d sweeps%u renders%u flushes%u", U.active, U.view, dt_dbg_sweeps, dt_dbg_renders, dt_dbg_flushes); } }
#endif
  if (!U.active) return false;
  if ((redraw & REDRAW_PLOT) && !dt_sweep_fresh) {
    // What is swept changed (update_frequencies() asks for REDRAW_PLOT too) and no sweep of
    // it has completed: measured[] still holds the old one, so show nothing until it has
    U.have = false; U.tune_have = 0;
    U.dirty = true;
  } else if (redraw & REDRAW_PLOT) {     // a sweep of what is on screen finished
    dt_sweep_fresh = false;
    dt_analyze(&U.res);
    U.have = true;
    if (U.view == V_CHECK || U.view == V_CHART) U.dirty = true;
    // Save the band picked with the arrows once it has stayed for 5 s, so
    // stepping through several bands is one flash write, not one per press
    if (U.band_save && dt_band >= 0 && chVTGetSystemTimeX() - U.band_time >= MS2ST(5000)) {
      U.band_save = 0;
      if (DT_BAND_NUM != dt_band_cfg(dt_band)) { DT_SET_BAND(dt_band_cfg(dt_band)); dt_save_config(); }
    }
    if (U.view == V_TUNE) {
      dt_tune_read(&U.tune_swr, &U.tune_r, &U.tune_x);
      if (U.tune_swr < 50.0f && (!U.tune_best || U.tune_swr < U.tune_best)) U.tune_best = U.tune_swr;
      U.tune_have = 1;
      U.dirty = true;
    }
  }
  if (U.dirty) dt_render();
  return true;
}

//------------------------------------------------------------------------------
// Enter / leave
//------------------------------------------------------------------------------
//------------------------------------------------------------------------------
// Built-in starter calibrations: a range with no calibration at all gets one in
// its preset slot, or in the first free slot when that one is taken. Calibrating
// the range replaces it.
//------------------------------------------------------------------------------
#ifndef DT_V2
#include "dt_starter.c"

static void dt_install_starters(void) {
  bool any = false;
  for (int k = 0; k < DT_STARTER_COUNT; k++) {
    const dt_starter_t *s = &dt_starters[k];
    const properties_t *p = get_properties(s->slot);
    // A starter from DT-1.02 or earlier had OPEN and SHORT swapped: replace it
    bool stale = p && p->_reserved == DT_CAL_STARTER && p->_cal_data[CAL_SHORT][0][0] != s->e[2][0][0];
    if (!stale && dt_cal_slot_for(s->f0, s->f1) >= 0) continue;
    int slot = s->slot;
    if (p && !stale) {                             // its preset slot is taken: the first free one
      slot = -1;
      for (int id = 0; id < SAVEAREA_MAX && slot < 0; id++) if (!get_properties(id)) slot = id;
      if (slot < 0) continue;
    }
    cal_frequency0 = s->f0;
    cal_frequency1 = s->f1;
    cal_sweep_points = DT_STARTER_POINTS;
    cal_status = CALSTAT_ED | CALSTAT_ES | CALSTAT_ER | CALSTAT_APPLY;
    for (int i = 0; i < DT_STARTER_POINTS; i++) {
      for (int t = 0; t < 3; t++) { cal_data[t][i][0] = s->e[t][i][0]; cal_data[t][i][1] = s->e[t][i][1]; }
      cal_data[CAL_THRU][i][0] = 1; cal_data[CAL_THRU][i][1] = 0;     // ET
      cal_data[CAL_ISOLN][i][0] = 0; cal_data[CAL_ISOLN][i][1] = 0;   // EX
    }
    current_props._reserved = DT_CAL_STARTER;
    caldata_save(slot);
    DT_LOG("starter cal -> slot %d", slot);
    any = true;
  }
  if (any) { int sl = dt_any_cal_slot(); if (sl >= 0) load_properties(sl); }
}
#endif // !DT_V2

void dt_ui_enter(void) {
  U.active = true;
  dt_apply_rotation();
  dt_go(V_MENU, dt_own_cal() ? M_CHECK : M_CAL);   // first run: point at Calibrate
}

void dt_ui_start(void) {
  DT_LOG("dt start flags %x band %d", DT_CFG_FLAGS, DT_CFG_BAND);
  U.cab_loss_hf = U.cab_loss_vhf = U.cab_loss_band = -1; U.cab_band = -1;   // Cable Check: nothing measured yet (0 is 160m)
  dt_itu_apply(dt_itu_load());                     // band edges + MODE table for the saved region
#ifdef DT_CUSTOM_RANGE
  dt_custom_load();                                // the custom range, if one was kept
#endif
  // Once: bring over calibrations from the stock layout (factory or DipStick 0.6)
  if (!(DT_CFG_FLAGS & DT_FLAG_IMPORTED)) {
    DT_CFG_FLAGS |= DT_FLAG_IMPORTED;              // marked first: never retried, even if it fails
    dt_save_config();
    dt_import_old_cal();
  }
  // Nothing calibrated at all: starter calibrations from the card, if there are any
  if (dt_any_cal_slot() < 0) { int n = dt_sd_restore(DT_CAL_FROM_SD); DT_LOG("sd starter %d", n); (void)n; }
#ifndef DT_V2
  // Ranges still with nothing: the built-in starter calibrations
  dt_install_starters();
#endif
  dt_ui_enter();
  // Power up on the last band used, if its calibration is still there
  int b = (int)DT_BAND_NUM - 1;
#ifdef DT_CUSTOM_RANGE
  if (b >= DT_BAND_COUNT) b = DT_BAND_NUM == DT_BAND_CFG_CUSTOM ? DT_BAND_CUSTOM : -1;
#endif
  if (b >= 0 && b < DT_BANDS_ALL && dt_band_cal_slot(b) >= 0) {
    dt_select_band(b);
    dt_go(V_CHECK, 0);
  }
#if defined(DT_V2) && DT_SMALL
  // 2.8": first start, or the touch was never calibrated: the crosses come up
  // before anything else (the default can send taps onto the title -> HELP).
  // Cancelled with the jog, they come back at the next power-on.
  if (dt_touch_needs_cal()) { ui_touch_cal_exec(); U.dirty = true; }
#endif
}

//------------------------------------------------------------------------------
// Calibration wizard
//------------------------------------------------------------------------------
static const uint8_t dt_cal_type[3] = {CAL_OPEN, CAL_SHORT, CAL_LOAD};

static void dt_cal_begin(uint8_t range) {
  freq_t lo, hi;
  U.cal_range = range;
  if (range < DT_CAL_PRESETS) {
    lo = dt_cal_ranges[range].lo; hi = dt_cal_ranges[range].hi;
    strcpy(dt_cal_name, dt_cal_ranges[range].name);
  } else {
    dt_view_range(dt_band, &lo, &hi);
    strcpy(dt_cal_name, dt_band_label(dt_band));
  }
  set_sweep_points(SWEEP_POINTS_MAX);
  set_sweep_frequency(ST_START, lo);
  set_sweep_frequency(ST_STOP, hi);
  cal_status = 0;
  U.cal_step = U.cal_done = U.cal_warn = U.cal_busy = 0;
#ifdef DT_CAL_MANAGE
  U.cal_inner = 0;
#endif
  dt_go(V_CAL_STEP, 0);
}


// What the part just measured on PORT 1 looks like, 0 if it looks right;
// 4 = the SHORT step shows the earlier OPEN was really a LOAD.
// Open and short read 180 degrees apart at every frequency (internal wiring
// shifts both equally), and a load reads far smaller than either.
// How strong the raw signal reads differs from unit to unit and falls off above
// 300 MHz (the generator runs on harmonics), so an OPEN on one unit can read as
// small as a LOAD does on another. With nothing to compare against yet, the
// OPEN step is never judged alone: the SHORT step compares the two (issue #45).
// Did the right part go on? Judged from the raw readings, by shape and not by size, so it holds on
// every band and on units with a weak signal (issue #45 showed that size alone does not):
//  - a real OPEN and SHORT are close to equal and opposite, so |o + s| is small next to |o - s|
//    (0.05 to 0.2 measured on an H4 from 1.5 MHz to 1 GHz; 0.8 or more with a LOAD in either place);
//  - a real LOAD sits well away from both (0.4 to 0.5 of the distance between them, measured).
// The OPEN step cannot be judged alone; a wrong part there shows up at the SHORT step.
// Between a clear pair (0.4 or less) and a clear wrong part (over 0.9) the SHORT step says nothing:
// a weak 2.8" H near 1 GHz read a correct pair as high as 0.58 (issue #72, measured on Lite, same
// rule), while another unit reads a LOAD at the OPEN step as low as 0.59. The LOAD step settles it:
// a LOAD that reads the same as the OPEN step did means one of the two was the wrong part.
static uint8_t dt_cal_check(uint8_t step) {
  int n = sweep_points, votes_load = 0, votes_open = 0, votes_short = 0, votes_open_load = 0, judged = 0, es_bad = 0;
  if (step == 0) return 0;
  for (int i = 0; i < n; i++) {
    const float *o = cal_data[CAL_OPEN][i], *s = cal_data[CAL_SHORT][i], *l = cal_data[CAL_LOAD][i];
    judged++;
    if (step == 1) {
      float sum2 = (o[0] + s[0]) * (o[0] + s[0]) + (o[1] + s[1]) * (o[1] + s[1]);
      float dif2 = (o[0] - s[0]) * (o[0] - s[0]) + (o[1] - s[1]) * (o[1] - s[1]);
      if (sum2 <= 0.81f * dif2) continue;                              // |o + s| <= 0.9 |o - s|: not clearly wrong
      float mo2 = o[0] * o[0] + o[1] * o[1], ms2 = s[0] * s[0] + s[1] * s[1];
      if (s[0] * o[0] + s[1] * o[1] > 0 && mo2 < 4 * ms2 && ms2 < 4 * mo2) votes_open++;   // the same part twice
      else if (ms2 < mo2) votes_load++;                                // this step read far smaller: a load
      else votes_open_load++;                                          // the OPEN step read far smaller
    } else {
      float span2 = (o[0] - s[0]) * (o[0] - s[0]) + (o[1] - s[1]) * (o[1] - s[1]);
      float dopen = (l[0] - o[0]) * (l[0] - o[0]) + (l[1] - o[1]) * (l[1] - o[1]);
      float dshort = (l[0] - s[0]) * (l[0] - s[0]) + (l[1] - s[1]) * (l[1] - s[1]);
      if (dopen < dshort) {                                            // within a quarter of the way: that part again
        if (dopen < 0.0625f * span2) {
          float sum2 = (o[0] + s[0]) * (o[0] + s[0]) + (o[1] + s[1]) * (o[1] + s[1]);
          if (sum2 <= 0.16f * span2) votes_open++;                     // OPEN and SHORT were a clear pair: this is the OPEN again
          else votes_open_load++;                                      // not clear which of the two was wrong
        }
      }
      else if (dshort < 0.0625f * span2) votes_short++;
      // Source match ES = (o' + s') / (o' - s'), with the LOAD taken off both. Any real bridge
      // keeps |ES| well under 1 (0.14 to 0.16 on an H4, at most 0.14 on the weak H of #72); the
      // same part at the OPEN and SHORT steps makes o' - s' about zero and |ES| huge, and the
      // calibration computed from it would read every load as SWR 1.00.
      float op0 = o[0] - l[0], op1 = o[1] - l[1], sp0 = s[0] - l[0], sp1 = s[1] - l[1];
      if ((op0 + sp0) * (op0 + sp0) + (op1 + sp1) * (op1 + sp1) >
          (op0 - sp0) * (op0 - sp0) + (op1 - sp1) * (op1 - sp1)) es_bad++;
    }
  }
  int half = judged / 2;
  if (!judged) return 0;
  if (step == 2 && votes_open + votes_open_load > half) return votes_open_load > votes_open ? 4 : 1;
  if (votes_open_load > half) return 4;
  if (votes_load > half) return 3;
  if (votes_open > half) return 1;
  if (votes_short > half) return 2;
  if (step == 2 && es_bad > half) return 5;          // OPEN and SHORT read alike: no IGNORE for this one
  return 0;
}

#ifndef DT_V2
// Where "This band only" saves; the preset ranges keep slots 0 to DT_CAL_PRESETS - 1. It used to
// be DT_CAL_PRESETS + (band & 3), so 40m, 2m, 23cm and Airband shared one slot, and the first
// band calibration usually replaced the stock calibration the import had just put there.
// Then one brought in was replaced only as a last resort, but a stock unit with four or more
// calibrations has every band slot imported, so each band calibration replaced the one before.
// Now: the same range calibrated again goes back into its own slot; otherwise a free slot, then
// a starter, then one brought in (imported or from the card), the narrowest first so a wide
// factory calibration goes last. When every band slot holds a band calibration made here, a
// preset's slot comes next if its brought-in calibration is used by no band: one that ranks above
// it covers its whole range (a calibration made here always does). Calibrating that preset asks
// first (dt_cal_start). Last, a band calibration made here, the old fixed slot first.
_Static_assert(SAVEAREA_MAX > DT_CAL_PRESETS, "a slot for This band only");
// (DT_CAL_WIDE below: the accurate ranges' slots. It is DT_CAL_PRESETS except with Everything.)
static bool dt_cal_brought(const properties_t *p) { return p->_reserved == DT_CAL_IMPORTED || p->_reserved == DT_CAL_FROM_SD; }
static int dt_band_only_slot(freq_t lo, freq_t hi) {
  int free_id = -1, starter = -1, brought = -1, unused = -1, own = -1;
  freq_t span = 0;
  for (int id = 0; id < SAVEAREA_MAX; id++) {
    const properties_t *p = get_properties(id);
    bool cal = p && (p->_cal_status & CALSTAT_APPLY);
    if (cal && p->_cal_frequency0 == lo && p->_cal_frequency1 == hi) return id;
    if (id < DT_CAL_WIDE) {
      if (unused < 0 && cal && dt_cal_brought(p) && dt_cal_slot_for(p->_cal_frequency0, p->_cal_frequency1) != id) unused = id;
      continue;
    }
#ifdef DT_CAL_EVERYTHING
    // Everything's slot is a band's slot until Everything is calibrated: nobody who does not use
    // it loses a slot to it. Once it is there, no band calibration takes its place.
    if (id == dt_cal_ranges[DT_CAL_WIDE].slot && cal && p->_cal_frequency0 == dt_cal_ranges[DT_CAL_WIDE].lo &&
        p->_cal_frequency1 == dt_cal_ranges[DT_CAL_WIDE].hi) continue;
#endif
    if (!cal) { if (free_id < 0) free_id = id; continue; }
    freq_t w = p->_cal_frequency1 - p->_cal_frequency0;
    if (p->_reserved == DT_CAL_STARTER) { if (starter < 0) starter = id; }
    else if (dt_cal_brought(p)) { if (brought < 0 || w < span) { brought = id; span = w; } }
    else if (own < 0 || id == DT_CAL_WIDE + (dt_band & 3)) own = id;
  }
  return free_id >= 0 ? free_id : starter >= 0 ? starter : brought >= 0 ? brought : unused >= 0 ? unused : own;
}
#endif

static void dt_cal_advance(void) {
  U.cal_warn = 0;
  U.cal_done |= 1 << U.cal_step;
  if (U.cal_step < 2) { U.cal_step++; U.dirty = true; return; }
  // All three done: compute and save
  cal_done();
  dt_cal_repair();                           // spikes where the generator changes mode
#ifdef DT_V2
  int slot = U.cal_range < DT_CAL_PRESETS ? dt_cal_ranges[U.cal_range].slot : DT_CAL_BAND_SLOT;
#else
  int slot = U.cal_range < DT_CAL_PRESETS ? dt_cal_ranges[U.cal_range].slot : dt_band_only_slot(cal_frequency0, cal_frequency1);
#endif
  current_props._reserved = 0;               // a new calibration is never "imported"
  U.cal_save_bad = caldata_save(slot) != 0 || !caldata_verify(slot);
  if (U.cal_save_bad) DT_LOG("cal save %d did not verify", slot);
#ifdef DT_CAL_MANAGE
  // A whole range replaces the older calibrations made here inside it (dt_cal_start() named them):
  // only now, with the new one saved and read back. (One of them in this range's own slot is
  // gone already: the save went over it.)
  for (int id = 0; id < SAVEAREA_MAX && !U.cal_save_bad; id++)
    if (id != slot && (U.cal_inner >> id & 1)) caldata_clear(id);
  U.cal_inner = 0;
#endif
#ifdef DT_S21
  // PORT 2: the THRU step comes next, and may be skipped. The calibration is complete and saved
  // already, so skipping it (or switching off here) loses nothing.
  if (!U.cal_save_bad) { U.thru_slot = (int8_t)slot; U.thru_ret = 0; U.cal_step = 3; U.dirty = true; return; }
#endif
  dt_go(V_CAL_DONE, 0);
}

// START on "This band only": if the slot it will save to holds a calibration another band is
// using, name that band and wait for START again (a tap on the row counts as START). Recalibrating
// the same band, a free slot, or a calibration no other band uses start at once. A preset asks the
// same only for a calibration made here outside its range: one This band only put in its slot.
// DT-2.0: an accurate range (HF ALL, VHF/UHF, LoRa/33cm) also names the calibrations made here
// inside it, which it replaces (dt_cal_inside), and waits for START again.
#ifdef DT_CAL_MANAGE
// The calibrations made on this unit for a narrower range inside lo..hi: their slots, one bit
// each. A band with its own older calibration keeps using it after its whole range is calibrated
// again (the narrowest wins), with the cable and adapters of that day, and its readings then
// differ from its neighbors' for no reason anyone can see. So HF ALL, VHF/UHF and LoRa/33cm
// replace them, and say so first. Everything does not: it is the rough one, used only where
// nothing else reaches. One brought in from the card or the stock firmware is left alone: a
// calibration made here already wins over it.
_Static_assert(SAVEAREA_MAX <= 8, "one bit per slot in a uint8_t");
static uint8_t dt_cal_inside(freq_t lo, freq_t hi) {
  uint8_t mask = 0;
  for (int id = 0; id < SAVEAREA_MAX; id++) {
    const properties_t *p = get_properties(id);
    if (p && (p->_cal_status & CALSTAT_APPLY) && !p->_reserved && p->_cal_frequency0 >= lo && p->_cal_frequency1 <= hi &&
        (p->_cal_frequency0 != lo || p->_cal_frequency1 != hi))
      mask |= (uint8_t)(1 << id);
  }
  return mask;
}
#endif

static void dt_cal_start(uint8_t range) {
#if defined(DT_CAL_EVERYTHING)
  uint8_t inside = range < DT_CAL_WIDE ? dt_cal_inside(dt_cal_ranges[range].lo, dt_cal_ranges[range].hi) : 0;
#elif defined(DT_CAL_MANAGE)                       // no Everything on this board: every preset is an accurate range
  uint8_t inside = range < DT_CAL_PRESETS ? dt_cal_inside(dt_cal_ranges[range].lo, dt_cal_ranges[range].hi) : 0;
#endif
  if (!U.cal_armed) {
    freq_t lo, hi;
    int s;
    if (range < DT_CAL_PRESETS) { lo = dt_cal_ranges[range].lo; hi = dt_cal_ranges[range].hi; s = dt_cal_ranges[range].slot; }
    else {                                         // the row is there only with a band chosen
      dt_view_range(dt_band, &lo, &hi);
#ifdef DT_V2
      s = DT_CAL_BAND_SLOT;
#else
      s = dt_band_only_slot(lo, hi);
#endif
    }
    const properties_t *p = get_properties(s);   // a slot without CALSTAT_APPLY is no band's: n stays 0
#ifdef DT_CAL_EVERYTHING
    if (p && range == DT_CAL_WIDE && p->_reserved == DT_CAL_STARTER) p = NULL;   // Everything over a starter in its slot: no question
#endif
    if (p && (DT_CAL_EXACT(range) ? p->_cal_frequency0 != lo || p->_cal_frequency1 != hi
                                  : p->_reserved == 0 && (p->_cal_frequency0 < lo || p->_cal_frequency1 > hi))) {
      int n = 0, first = 0, skip = range < DT_CAL_PRESETS ? -1 : dt_band;   // a preset is no band's
      for (int b = 0; b < DT_BANDS_ALL; b++)       // (the custom range counts as a band here)
        if (b != skip && dt_band_cal_slot(b) == s && !n++) first = b;
      if (n) {
        strcpy(dt_cal_warn, CN("Replaces what ", "将替换 ")); strcat(dt_cal_warn, dt_band_label(first));
        strcat(dt_cal_warn, n > 1 ? CN(" and others use", " 及其他使用") : CN(" uses", " 使用"));
        strcat(dt_cal_warn, CN(". START again.", "。请重新开始。"));
        U.cal_armed = 1; U.dirty = true; return;
      }
    }
  }
#ifdef DT_CAL_MANAGE
  if (inside && U.cal_armed < 2) {                 // name one, count the rest, and wait for START again
    int n = 0;
    const char *name = CN("older", "旧校准");                    // one no band has as its own: made for a custom range since changed
    for (int id = 0; id < SAVEAREA_MAX; id++) n += inside >> id & 1;
    for (int b = DT_BANDS_ALL - 1; b >= 0; b--) {
      freq_t lo, hi;
      dt_view_range(b, &lo, &hi);
      int sl = hi > lo ? dt_cal_slot_for(lo, hi) : -1;
      const properties_t *q = sl >= 0 ? get_properties(sl) : NULL;
      if (q && (inside >> sl & 1) && q->_cal_frequency0 == lo && q->_cal_frequency1 == hi) name = dt_band_label(b);
    }
    char *w = dt_cal_warn;                         // "Replaces your 20m calibration and 2 more. START again."
#ifdef DT_CJK
    strcpy(w, "将替换你的 "); strcat(w, name); strcat(w, " 校准");
    if (n > 1) { strcat(w, "，另有 "); dt_fmt_uint(w + strlen(w), (uint32_t)(n - 1)); strcat(w, " 个波段校准"); }
    strcat(w, "。请重新开始。");
#else
    strcpy(w, CN("Replaces your ", "将替换你的 ")); strcat(w, name); strcat(w, CN(" calibration", " 校准"));
    if (n > 1) { strcat(w, CN(" and ", " 和 ")); dt_fmt_uint(w + strlen(w), (uint32_t)(n - 1)); strcat(w, CN(" more", " 个")); }
    else strcat(w, CN(" too", " 也"));
    strcat(w, CN(". START again.", "。请重新开始。"));
#endif
    U.cal_armed = 2; U.dirty = true; return;
  }
#endif
  U.cal_armed = 0;
  dt_cal_begin(range);
#ifdef DT_CAL_MANAGE
  U.cal_inner = inside;
#endif
}

#ifdef DT_CAL_MANAGE
// The calibration made on this unit that row i of Calibrate stands for (its slot), or -1: a range
// calibrated here, in its own slot, or for This band only the band's own calibration. It is what
// the row shows in green, and what CLEAR removes.
static int dt_cal_row_slot(int i) {
  freq_t lo, hi;
  int sl;
  if (i < DT_CAL_PRESETS) { lo = dt_cal_ranges[i].lo; hi = dt_cal_ranges[i].hi; sl = dt_cal_ranges[i].slot; }
  else {
    if (dt_band < 0) return -1;
    dt_view_range(dt_band, &lo, &hi);
    sl = dt_cal_slot_for(lo, hi);
  }
  const properties_t *p = sl >= 0 ? get_properties(sl) : NULL;
  return p && (p->_cal_status & CALSTAT_APPLY) && !p->_reserved && p->_cal_frequency0 == lo && p->_cal_frequency1 == hi ? sl : -1;
}

// CLEAR on Calibrate: remove the highlighted row's calibration, on the second press. A band that
// used it then uses the next one that covers it (20m with its own calibration cleared: HF ALL),
// and a range left with nothing gets its starter back.
static void dt_cal_clear(void) {
  int sl = dt_cal_row_slot(U.sel);
  U.cal_armed = 0;
  U.dirty = true;
  if (sl < 0) return;
  if (!U.clr_armed) { U.clr_armed = 1; return; }
  U.clr_armed = 0;
  caldata_clear(sl);
#ifndef DT_V2                                      // the ports have no starter calibrations
  dt_install_starters();
#endif
  if (dt_band >= 0) dt_select_band(dt_band);       // what was in use may be the one just removed
  else { int any = dt_any_cal_slot(); if (any >= 0) load_properties(any); else cal_status &= ~CALSTAT_APPLY; }
  U.have = false;
}
#endif

// The SHORT step showed the OPEN was really a LOAD: back to step 1
static void dt_cal_redo_open(void) {
  U.cal_step = 0; U.cal_done = 0; U.cal_warn = 0;
  U.dirty = true;
}

#ifdef DT_S21
static void dt_thru_measure(void);
#endif
static void dt_cal_measure(void) {
#ifdef DT_S21
  if (U.cal_step == 3) { dt_thru_measure(); return; }
#endif
  U.cal_busy = 1; U.cal_warn = 0;
  dt_render();                                     // show "measuring" first
  last_button = 0;
  cal_collect(dt_cal_type[U.cal_step]);
  U.cal_busy = 0;
  U.cal_warn = dt_cal_check(U.cal_step);
  if (!U.cal_warn) dt_cal_advance();
  U.dirty = true;
}

//------------------------------------------------------------------------------
// Multi-band scan: each band of the group, with its own saved calibration
//------------------------------------------------------------------------------
static void dt_multi_reset(void) {
  int n = dt_groups[U.multi_group].count;
  U.multi_n = n > DT_MULTI_MAX ? DT_MULTI_MAX : n;
  for (int i = 0; i < U.multi_n; i++) U.multi_state[i] = 0;
}

//------------------------------------------------------------------------------
// Cable Check: sweep with the HF calibration (long cables, loss at 28 MHz), with
// the VHF/UHF one for short cables (finer) and loss at 146 MHz, and with the
// LoRa one, when there is one, for loss at 868 and 915 MHz
//------------------------------------------------------------------------------
// Loss at every table band, and the band in use, that this sweep covers
static void dt_cable_losses(void) {
  for (int i = 0; i < DT_LOSS_TBL; i++)
    if (dt_loss_tbl[i].f >= frequency0 && dt_loss_tbl[i].f <= frequency1) U.cab_tbl[i] = dt_cable_loss_at(dt_loss_tbl[i].f);
  if (dt_band >= 0) {
    freq_t f = dt_band_center(dt_band);
    if (f >= frequency0 && f <= frequency1) { U.cab_loss_band = dt_cable_loss_at(f); U.cab_band = dt_band; }
  }
}

static void dt_cable_measure(void) {
  int sa = dt_cal_slot_for(3000000, 28000000), sb = dt_cal_slot_for(50000000, 200000000);
  int sc = dt_cal_slot_for(860000000, 930000000);
  if (sc == sa || sc == sb) sc = -1;              // already swept
  U.cab.flags = 0; U.cab_loss_hf = U.cab_loss_vhf = U.cab_loss_band = -1; U.cab_band = -1;
  for (int i = 0; i < DT_LOSS_TBL; i++) U.cab_tbl[i] = -1;
  U.cab_nocal = sa < 0 && sb < 0 && sc < 0;
  if (U.cab_nocal) { U.dirty = true; return; }
  U.cab_busy = 1;
  dt_render();
  dt_cable_t a = {0}, b = {0}, c = {0};
  if (sa >= 0) {
    load_properties(sa);
    dt_sweep_now(cal_frequency0, cal_frequency1, SWEEP_POINTS_MAX);
    dt_cable_analyze(&a, 3600000, 28000000);
    if (!(a.flags & DT_CABLE_LOADED)) { U.cab_loss_hf = a.loss_hi; dt_cable_losses(); }
  }
  float len_a = DT_C_MPS * 0.66f * a.delay / 2;
  if (sb >= 0) {
    load_properties(sb);
    dt_sweep_now(cal_frequency0, cal_frequency1, SWEEP_POINTS_MAX);
    dt_cable_analyze(&b, 50000000, 146000000);
    if (!(b.flags & DT_CABLE_LOADED)) { U.cab_loss_vhf = b.loss_hi; dt_cable_losses(); }
  }
  if (sc >= 0) {                                  // LoRa: loss only (too fine to follow long cables)
    load_properties(sc);
    dt_sweep_now(cal_frequency0, cal_frequency1, SWEEP_POINTS_MAX);
    dt_cable_analyze(&c, 868000000, 915000000);
    if (!(c.flags & DT_CABLE_LOADED)) dt_cable_losses();
  }
  // Short cables: the VHF sweep turns the phase further, so it is finer.
  // Long ones: only the HF sweep can follow the phase without skipping turns.
  bool a_ok = (a.flags & DT_CABLE_VALID) && !(a.flags & DT_CABLE_ALIAS);
  bool b_ok = (b.flags & DT_CABLE_VALID) && !(b.flags & DT_CABLE_ALIAS);
  U.cab = b_ok && (!a_ok || len_a < 15.0f) ? b : a_ok ? a : (a.flags ? a : b.flags ? b : c);
  U.cab_busy = 0;
  last_button = 0;
  if (dt_band >= 0) dt_select_band(dt_band);
  else { int sl = dt_any_cal_slot(); if (sl >= 0) load_properties(sl); }
  U.dirty = true;
  DT_LOG("cable flags %x delay %d ps", U.cab.flags, (int)(U.cab.delay * 1e12f));
}

static void dt_vf_clear(void) {
  DT_CFG_FLAGS &= (uint8_t)~(DT_FLAG_VF_CUSTOM | DT_FLAG_VF_B4);
  DT_CFG_BAND &= (uint8_t)~DT_BAND_VF_MASK;
}

static void dt_vf_save(int hh) {
  if (hh < 0) hh = 0;
  if (hh > 99) hh = 99;
  DT_CFG_THEME = (uint8_t)((DT_CFG_THEME & 0x0F) | ((hh & 0x0F) << 4));
  if (hh & 0x10) DT_CFG_FLAGS |= DT_FLAG_VF_B4; else DT_CFG_FLAGS &= (uint8_t)~DT_FLAG_VF_B4;
  DT_CFG_FLAGS |= DT_FLAG_VF_CUSTOM;
  uint8_t band = (uint8_t)(DT_CFG_BAND & (uint8_t)~DT_BAND_VF_MASK);
  if (hh & 0x20) band |= 0x20;
  if (hh & 0x40) band |= 0x40;
  DT_CFG_BAND = band;
  dt_save_config();
}

static void dt_coax_set(int c) {
  if (c < 0 || c >= DT_COAX_COUNT) return;
  if (!dt_vf_on() && c == DT_COAX_IDX) return;
  dt_vf_clear();
  DT_CFG_THEME = (uint8_t)((DT_CFG_THEME & 0x0F) | (c << 4));
  dt_save_config();
}

static void dt_coax_open(void) {
  if (U.cab_busy) return;
  U.cab_pick = 1;
  U.vf_edit = 0;
  U.cab_pick_sel = dt_vf_on() ? 0 : DT_COAX_IDX;   // the saved nibble is not a cable while custom is on
  U.dirty = true;
}

static void dt_coax_close(void) {
  U.cab_pick = 0;
  U.dirty = true;
}

static void dt_coax_choose(int c) {
  U.cab_pick = 0;
  U.vf_edit = 0;
  dt_coax_set(c);
  U.dirty = true;
}

// Custom velocity factor: the box shows a fixed "0." and two blank digits.
static void dt_vf_open(void) {
  U.vf_edit = 1;
  U.vf_n = 0;
  U.vf_d0 = 0;
  U.vf_d1 = 0;
  U.vf_key = 0;
  U.vf_err = 0;
  U.dirty = true;
}

static void dt_vf_digit(int d) {
  U.vf_err = 0;
  if (U.vf_n >= 2) return;                 // both digits are in: backspace first
  if (U.vf_n == 0) U.vf_d0 = (uint8_t)d;
  else U.vf_d1 = (uint8_t)d;
  U.vf_n++;
  U.dirty = true;
}

static void dt_vf_bs(void) {
  U.vf_err = 0;
  if (U.vf_n > 0) U.vf_n--;
  U.dirty = true;
}

static void dt_vf_commit(void) {
  if (U.vf_n == 0) {                       // nothing typed: keep the cable already chosen
    U.vf_edit = 0;
    U.cab_pick = 0;
    U.vf_err = 0;
    U.dirty = true;
    return;
  }
  if (U.vf_n < 2) { U.vf_err = 1; U.dirty = true; return; }
  if (U.vf_d0 * 10 + U.vf_d1 < DT_VF_MIN) { U.vf_err = 2; U.dirty = true; return; }   // no real coax is that slow
  dt_vf_save(U.vf_d0 * 10 + U.vf_d1);
  U.vf_edit = 0;
  U.cab_pick = 0;
  U.vf_err = 0;
  U.dirty = true;
}

// Keypad order: 1 2 3 / 4 5 6 / 7 8 9 / backspace 0 OK
static void dt_vf_fire(int key) {
  static const int8_t act[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, -1, 0, -2};
  if (key < 0 || key > 11) return;
  U.vf_key = (uint8_t)key;
  int v = act[key];
  if (v >= 0) dt_vf_digit(v);
  else if (v == -1) dt_vf_bs();
  else dt_vf_commit();
}

static void dt_vf_nudge(int dir) {
  int hh = dt_vf_hh() + (dir > 0 ? 1 : -1);
  if (hh < DT_VF_MIN || hh > 99 || hh == dt_vf_hh()) { U.dirty = true; return; }
  dt_vf_save(hh);
  U.dirty = true;
}

static void dt_multi_scan(void) {
  int first = dt_groups[U.multi_group].first;
  int loaded = -1;
  dt_multi_reset();
  U.multi_busy = 1;
  for (int i = 0; i < U.multi_n; i++) {
    int b = first + i, slot = dt_band_cal_slot(b);
    if (slot < 0) { U.multi_state[i] = 2; continue; }
    U.multi_state[i] = 3;
    dt_render();
    if (slot != loaded) { load_properties(slot); loaded = slot; }
    dt_sweep_now(dt_band_lo(b), dt_band_hi(b), 51);
    int imin = 0;
    float smin = INFINITY;
    for (int k = 0; k < sweep_points; k++) {
      float s = dt_swr_point(k);
      if (s < smin) { smin = s; imin = k; }
    }
    U.multi_swr[i] = smin;
    U.multi_f[i] = getFrequency(imin);
    U.multi_state[i] = 1;
  }
  U.multi_busy = 0;
  last_button = 0;
  // Back to the band in use, if any, so Antenna Check carries on where it was
  if (dt_band >= 0) dt_select_band(dt_band);
  U.dirty = true;
}

#ifdef DT_S21
//------------------------------------------------------------------------------
// PORT 2 (DT-2.0): Loss / Gain, Filter Check and Choke Check measure what gets
// from PORT 1 to PORT 2. They need a calibration with the THRU step.
//------------------------------------------------------------------------------
// The calibration the PORT 2 screen that is open uses: one with the THRU step (thru 1), or any,
// the one the THRU step would be added to (thru 0). -1: none. Loss / Gain and Filter Check work
// on the band in use; Choke Check on all of HF, 160m to 10m, whatever band is in use.
// Choke Check's group g (0 HF, 1 6m and 2m): its first row, the range it sweeps, its calibration
static int dt_choke_range(int g, freq_t *l, freq_t *h) {
  int a = g ? DT_CHOKE_HF : 0;
  *l = dt_band_lo(DT_CHOKE_FIRST + a);
  *h = dt_band_hi(DT_CHOKE_FIRST + (g ? DT_CHOKE_N : DT_CHOKE_HF) - 1);
  return a;
}
static int dt_choke_slot(int g, int thru) {
  freq_t l, h;
  dt_choke_range(g, &l, &h);
  return dt_s21_slot(l, h, l, h, thru);
}
static int dt_s21_cal(int thru) {
  freq_t l, h, wl, wh;
  if (U.view == V_CHOKE) return dt_choke_slot(U.sel >= DT_CHOKE_HF, thru);
  else {
    // The one that shows most of the wide sweep, so WIDE is wide; only Loss / Gain on the band
    // alone takes the finest one that covers the band (thru 0, the one to add the step to: the wide one).
    l = dt_band_lo(dt_band); h = dt_band_hi(dt_band);
    dt_s21_window(dt_band, !thru || U.view != V_CHART || U.s21_wide, &wl, &wh);
  }
  return dt_s21_slot(l, h, wl, wh, thru);
}
// 0 ready, 1 the band's calibration has no THRU step, 2 nothing calibrated covers the band
static uint8_t dt_s21_need(void) { return dt_s21_cal(1) >= 0 ? 0 : dt_s21_cal(0) >= 0 ? 1 : 2; }

// The live sweep of Loss / Gain for the band in use: the band as Antenna Check sweeps it, or
// wide, as far as the calibration reaches. Without a THRU step the band is left as it is.
static void dt_s21_setup(void) {
  freq_t l, h;
  U.s21_need = dt_s21_need();
  U.have = false; U.dirty = true;
  if (U.s21_need) return;
  load_properties(dt_s21_cal(1));
  dt_s21_window(dt_band, U.s21_wide, &l, &h);
  if (l < cal_frequency0) l = cal_frequency0;
  if (h > cal_frequency1) h = cal_frequency1;
  set_sweep_points(SWEEP_POINTS_MAX);
  set_sweep_frequency(ST_START, l);
  set_sweep_frequency(ST_STOP, h);
}

static void dt_choke_reset(void) {
  U.multi_n = DT_CHOKE_N > DT_MULTI_MAX ? DT_MULTI_MAX : DT_CHOKE_N;
  for (int i = 0; i < U.multi_n; i++) U.multi_state[i] = 0;
}

// Open a PORT 2 screen on the band in use: V_CHART (Loss / Gain), V_FILTER or V_CHOKE
static void dt_s21_open(uint8_t view) {
  if (dt_band < 0 && view != V_CHOKE) { dt_go(V_GROUPS, 0); return; }   // no band yet: pick one first, as the charts do
  if (view == V_CHART) {
    U.chart = DT_CHART_LOSS; U.chart_adv = 1; U.mk_set = 0;
    dt_go(V_CHART, 0);
    dt_s21_setup();
    return;
  }
  dt_go(view, 0);                                  // (first: leaving Loss / Gain puts the band back)
  U.s21_need = dt_s21_need();
  if (view == V_CHOKE) {
    dt_choke_reset();
#ifdef DT_CHOKE_JIG
    U.ck_step = U.ck_jig = U.ck_done = U.ck_err = 0; U.ck_jbad = U.ck_bad = 0;   // the leads may not be the same ones
#endif
  }
  // Filter Check rates the filter for the band in use: a result for another band is not this one's
  else if (U.fl_bl != dt_band_lo(dt_band) || U.fl_bh != dt_band_hi(dt_band)) U.fl_state = 0;
}

// The THRU step. It is added to a calibration that is complete and saved: the three steps just
// done, or an older one that a PORT 2 screen needs it in. PORT 1 joined to PORT 2 with a cable
// is measured over the calibration's own points and the calibration is saved again with it.
// The sweep is put on those points first: cal_collect() starts a new calibration on any other.
static void dt_thru_arm(void) {
  load_properties(U.thru_slot);
  set_sweep_points(cal_sweep_points);
  set_sweep_frequency(ST_START, cal_frequency0);
  set_sweep_frequency(ST_STOP, cal_frequency1);
}
static void dt_thru_open(uint8_t ret) {
  int slot = dt_s21_cal(0);
  if (slot < 0) return;
  dt_go(V_CAL_STEP, 0);
  U.thru_slot = (int8_t)slot; U.thru_ret = ret;
  dt_thru_arm();
  strcpy(dt_cal_name, dt_slot_name(slot));
  U.cal_step = 3; U.cal_done = 7; U.cal_warn = 0; U.cal_busy = 0;
}
// Out of the THRU step: back to the PORT 2 screen that asked for it, or on to the end of the
// calibration steps
static void dt_thru_leave(void) {
  uint8_t v = U.thru_ret;
  U.thru_ret = 0; U.cal_warn = 0;
  if (!v) { dt_go(V_CAL_DONE, 0); return; }
  if (dt_band >= 0) dt_select_band(dt_band);       // the band again as Antenna Check has it
  U.have = false;
  dt_s21_open(v);
}
static void dt_thru_skip(void) {
  load_properties(U.thru_slot);                    // the calibration as it was saved
  dt_thru_leave();
}
static void dt_thru_measure(void) {
  U.cal_busy = 1; U.cal_warn = 0;
  dt_render();                                     // show "measuring" first
  last_button = 0;
  cal_collect(CAL_THRU);
  U.cal_busy = 0;
  // PORT 2 hears next to nothing: the cable is not on both ports. Judged against the reflection
  // tracking term, which is as large as an OPEN reads on this unit at this frequency, so a weak
  // generator (above 900 MHz) is not taken for a missing cable.
  int n = sweep_points, weak = 0;
  for (int i = 0; i < n; i++) {
    const float *t = cal_data[CAL_THRU][i], *e = cal_data[ETERM_ER][i];
    if (t[0] * t[0] + t[1] * t[1] < 1e-3f * (e[0] * e[0] + e[1] * e[1])) weak++;
  }
  if (weak > n / 2) { dt_thru_arm(); U.cal_warn = 6; U.dirty = true; return; }   // not kept
  cal_done();
  dt_cal_repair();
  U.cal_save_bad = caldata_save(U.thru_slot) != 0 || !caldata_verify(U.thru_slot);
  if (U.cal_save_bad) U.thru_ret = 0;              // flash did not keep it: the end of the steps says so
  dt_thru_leave();
}

// What a PORT 2 screen cannot work without: the THRU step, or first a calibration for the band
static void dt_s21_fix(uint8_t view) {
  if (U.s21_need == 1) { dt_thru_open(view); return; }
  int sel = view == V_CHOKE ? U.sel >= DT_CHOKE_HF : DT_CAL_SEL_BAND; // Choke Check: HF ALL or VHF/UHF
  for (int i = 0; view != V_CHOKE && i < DT_CAL_WIDE; i++)
    if (dt_band_lo(dt_band) >= dt_cal_ranges[i].lo && dt_band_hi(dt_band) <= dt_cal_ranges[i].hi) { sel = i; break; }
  dt_go(V_CAL_SETUP, sel);
}

// The mean over lo..hi of the sweep in memory, in dB (five points)
static float dt_s21_band_db(freq_t lo, freq_t hi) {
  float s = 0;
  for (int k = 0; k < 5; k++) s += dt_s21_db_at(lo + (freq_t)((uint64_t)(hi - lo) * (unsigned)k / 4));
  return s / 5;
}

// Filter Check: one wide sweep to see what kind of filter it is and what it does to half, twice
// and three times the band's frequency, then a closer one around its edges.
static void dt_filter_measure(void) {
  freq_t wl, wh, bl = dt_band_lo(dt_band), bh = dt_band_hi(dt_band), c = bl / 2 + bh / 2;
  U.s21_need = dt_s21_need();
  if (U.s21_need) { U.dirty = true; return; }
  U.fl_busy = 1;
  dt_render();
  load_properties(dt_s21_cal(1));
  dt_s21_window(dt_band, 1, &wl, &wh);
  if (wl < cal_frequency0) wl = cal_frequency0;
  if (wh > cal_frequency1) wh = cal_frequency1;
  dt_sweep_now(wl, wh, SWEEP_POINTS_MAX);
  dt_filter_analyze(&U.fl, -200.0f);
  U.fl_loss = dt_s21_band_db(bl, bh);
  for (int k = 0; k < 3; k++) {
    freq_t f = k ? c * (freq_t)(k + 1) : c / 2;
    U.fl_blk[k] = f >= wl && f <= wh ? dt_s21_db_at(f) : 1.0f;
  }
  if (U.fl.type >= DT_FILT_BAND) {
    freq_t zl, zh, w = U.fl.f_hi - U.fl.f_lo;
    if (U.fl.type == DT_FILT_LOW)       { zl = U.fl.f_hi - U.fl.f_hi / 3; zh = U.fl.f_hi + U.fl.f_hi / 3; }
    else if (U.fl.type == DT_FILT_HIGH) { zl = U.fl.f_lo - U.fl.f_lo / 3; zh = U.fl.f_lo + U.fl.f_lo / 3; }
    else                                { zl = U.fl.f_lo > w ? U.fl.f_lo - w : 0; zh = U.fl.f_hi + w; }
    if (zl < wl) zl = wl;
    if (zh > wh) zh = wh;
    if (zh > zl + 10000) {
      dt_filter_t z;
      dt_sweep_now(zl, zh, SWEEP_POINTS_MAX);
      dt_filter_analyze(&z, U.fl.peak_db);
      if (z.type == U.fl.type) U.fl = z;
      if (bl >= zl && bh <= zh) U.fl_loss = dt_s21_band_db(bl, bh);
    }
  }
  // Is the band in use inside what passes (for a notch: inside what is blocked)?
  U.fl_inside = U.fl.type == DT_FILT_LOW  ? bh <= U.fl.f_hi :
                U.fl.type == DT_FILT_HIGH ? bl >= U.fl.f_lo :
                U.fl.type == DT_FILT_NOTCH ? bh >= U.fl.f_lo && bl <= U.fl.f_hi :
                                             bl >= U.fl.f_lo && bh <= U.fl.f_hi;
  U.fl_busy = 0; U.fl_state = 1; U.fl_bl = bl; U.fl_bh = bh;
  last_button = 0;
  dt_select_band(dt_band);                         // the band again as Antenna Check has it
  U.have = false; U.dirty = true;
}

// Choke Check: the loss through the choke at the middle of every HF band, from one sweep per
// calibration (as a rule one: HF ALL with the THRU step). A choke between the two center pins is
// an impedance Z in series in a 100 ohm loop, so S21 = 100 / (100 + Z): 30 dB down is about 3 k ohm.
#ifdef DT_CHOKE_JIG
// The jig, kept at each row's point: [0] S21 and [1] S11 with the leads joined, [2] S21 with them apart
static float dt_ck_jig[DT_CHOKE_N][3][2];
static void dt_cdiv(const float *a, const float *b, float *o) {   // o = a / b
  float d = b[0] * b[0] + b[1] * b[1] + 1e-18f;
  float re = (a[0] * b[0] + a[1] * b[1]) / d;
  o[1] = (a[1] * b[0] - a[0] * b[1]) / d; o[0] = re;
}
static const float dt_ck_none[3][2] = {{1, 0}, {0, 0}, {0, 0}};   // no jig measured: nothing taken out
#endif
// step 0: the choke; with DT_CHOKE_JIG, 1: the jig with its leads joined, 2: apart
static void dt_choke_measure(int step) {
  if (!step) {
    dt_choke_reset();
#ifdef DT_CHOKE_JIG
    U.ck_bad = U.ck_jbad;                          // a warning from the reading before goes; what the leads showed stays
#endif
  }
#ifdef DT_CHOKE_JIG
  int unjoined = 0;                                // groups with a row that did not read as joined
  U.ck_err = 0;
#endif
  U.multi_busy = 1;
  dt_render();
  for (int i = 0; i < U.multi_n; i++) {
    int b = DT_CHOKE_FIRST + i;
    freq_t gl, gh;
    int g = i >= DT_CHOKE_HF, s = dt_choke_slot(g, 1);
    if (s < 0) continue;                           // that group has no calibration with the THRU step: "-"
    if (i == dt_choke_range(g, &gl, &gh)) {        // a group's first row: its sweep
      load_properties(s);
      dt_sweep_now(gl, gh, SWEEP_POINTS_MAX);
    }
    freq_t c = dt_band_lo(b) / 2 + dt_band_hi(b) / 2;
    int k = (int)(((uint64_t)(c - gl) * (unsigned)(sweep_points - 1) + (gh - gl) / 2) / (gh - gl));
    float sv[2] = {measured[1][k][0], measured[1][k][1]};
#ifdef DT_CHOKE_JIG
    float (*j)[2] = dt_ck_jig[i];
    if (step) {                                    // keep the jig's point
      float o[2];
      if (step == 1) {
        j[0][0] = sv[0]; j[0][1] = sv[1]; j[1][0] = measured[0][k][0]; j[1][1] = measured[0][k][1];
        j[2][0] = j[2][1] = 0;                     // apart: not yet
        U.ck_jig |= 1 << g;
        U.ck_jbad &= ~(1 << i); U.ck_bad &= ~(1 << i);
        // Joined leads read near 1 after the THRU step. Under 0.3 on the group's lowest row (or 0.05
        // on any) they were not joined, or a choke was still between them: dividing by so little
        // shows a choke as gain. Under 0.3 higher up, the leads are too long for that band
        float jp = sv[0] * sv[0] + sv[1] * sv[1];
        if (!(jp > 0.0025f) || (jp < 0.09f && (i == 0 || i == DT_CHOKE_HF))) unjoined |= 1 << g;
        else if (jp < 0.09f) { U.ck_jbad |= 1 << i; U.ck_bad |= 1 << i; }
      } else {
        dt_cdiv(sv, j[0], o);
        float a = o[0] * o[0] + o[1] * o[1];
        // Over 0.15 (1.7 pF on 2m) the leads couple or resonate: no small admittance beside the choke
        if (a > 0.0225f) { U.ck_jbad |= 1 << i; U.ck_bad |= 1 << i; }
        if (a < 0.49f) { j[2][0] = sv[0]; j[2][1] = sv[1]; }   // 0.7 or more: the leads were still joined
        else if (i == DT_CHOKE_HF) U.ck_err = 2;                // (judged on 6m: long leads can resonate on 2m)
      }
      continue;
    }
    // The choke is in series between the ports, with PORT 2 and the leads (Zl) after it, so its
    // S21 = (50 + Zl) / (50 + Zl + Z). Divided by the joined jig's, s / (1 - s) is (50 + Zl) / Z.
    // What gets across the leads apart is an admittance beside the choke's, so it comes off, and
    // 1 - S11 of the joined jig, 100 / (50 + Zl), leaves y = 100 / Z.
    if (!(U.ck_jig >> g & 1)) j = (float (*)[2])dt_ck_none;
    float y[2], d[2], o[2];
    dt_cdiv(sv, j[0], sv);
    d[0] = 1 - sv[0]; d[1] = -sv[1]; dt_cdiv(sv, d, y);
    dt_cdiv(j[2], j[0], o);
    d[0] = 1 - o[0]; d[1] = -o[1]; dt_cdiv(o, d, o);
    y[0] -= o[0]; y[1] -= o[1];
    d[0] = 1 - j[1][0]; d[1] = -j[1][1];
    sv[0] = y[0] * d[0] - y[1] * d[1]; sv[1] = y[0] * d[1] + y[1] * d[0];
    float p = sv[0] * sv[0] + sv[1] * sv[1] + 1e-12f;
    float zr = 100.0f * sv[0] / p, zi = -100.0f * sv[1] / p;           // Z = 100 / y
    U.multi_swr[i] = -vna_log10f_x_10(((100 + zr) * (100 + zr) + zi * zi) * 1e-4f);   // S21 = 100 / (100 + Z)
    // R below 0: no choke does that, so it is the jig. Not judged under -60 dB, what the H4 cannot
    // tell from nothing: there the sign of R is only noise.
    if (U.multi_swr[i] >= -60.0f && zr < -5 && zr < -0.2f * fabsf(zi)) U.ck_bad |= 1 << i;
#else
    float p = sv[0] * sv[0] + sv[1] * sv[1];
    if (p < 1e-12f) p = 1e-12f;
    U.multi_swr[i] = vna_log10f_x_10(p);
    float zr = 100.0f * (sv[0] / p - 1.0f), zi = 100.0f * sv[1] / p;  // Z = 100 (1 / S21 - 1)
#endif
    U.multi_f[i] = (freq_t)vna_sqrtf(zr * zr + zi * zi);
    U.multi_state[i] = 1;
  }
#ifdef DT_CHOKE_JIG
  U.ck_jig &= ~unjoined;
#endif
  U.multi_busy = 0;
  last_button = 0;
  if (dt_band >= 0) dt_select_band(dt_band);       // the band again as Antenna Check has it
  U.have = false; U.dirty = true;
}
#ifdef DT_CHOKE_JIG
// MEASURE while Choke Check reads its leads: the step in hand, and on to the next if it read as it should
static void dt_choke_leads(void) {
  dt_choke_measure(U.ck_step);
  if (U.ck_step == 1) { if (U.ck_jig >> 1 & 1) U.ck_step = 2; else U.ck_err = 1; }
  else if (!U.ck_err) { U.ck_step = 0; U.ck_done = 1; dt_choke_reset(); }   // (readings from before had the leads in them)
  U.dirty = true;
}
#endif
#endif // DT_S21

//------------------------------------------------------------------------------
// Actions
//------------------------------------------------------------------------------
static int dt_list_len(void) {
  switch (U.view) {
    case V_MENU:      return M_COUNT;
    case V_ADV:       return A_COUNT;
    case V_MULTI:     return U.multi_n;
#ifdef DT_S21
    case V_CHOKE:     return U.multi_n;
#endif
#ifdef DT_CUSTOM_RANGE
    case V_GROUPS:    return DT_GROUPS + 1;        // and Custom range
    case V_CUSTOM:    return 3;
#else
    case V_GROUPS:    return DT_GROUPS;
#endif
    case V_BANDS:     return dt_groups[U.group].count;
    case V_CAL_SETUP: return dt_band >= 0 ? DT_CAL_PRESETS + 1 : DT_CAL_PRESETS;
    case V_SETTINGS:  return S_COUNT;
    case V_SAVED:     return dt_saved_count();
  }
  return 0;
}

//------------------------------------------------------------------------------
// Coax Test (measurement shared with DipStick Lite, in dt_analyzer.c)
//------------------------------------------------------------------------------
#define DT_CX_NOCAL   1
#define DT_CX_LOADED  2
#define DT_CX_LONG    3
#define DT_CX_NOSHORT 4
#define DT_CX_SHORTED 5
static const int16_t dt_cx_steps[3] = {1, 10, 100};   // 0.1, 1, 10 ft or m

static float dt_cx_len_m(void) {
  float v = U.cx_len10 / 10.0f;
  return (DT_CFG_FLAGS & DT_FLAG_METRES) ? v : v / 3.28084f;
}
static void dt_cx_restore(void) {
  U.cx_busy = 0;
  last_button = 0;
  if (dt_band >= 0) dt_select_band(dt_band);
  else { int sl = dt_any_cal_slot(); if (sl >= 0) load_properties(sl); }
  U.dirty = true;
}
static void dt_cx_open(void) {
  U.cx_busy = 1; U.cx_err = 0;
  dt_render();
  if (dt_coaxtest_open(&U.cx) < 0 || !(U.cx.flags & DT_CABLE_VALID)) U.cx_err = DT_CX_NOCAL;
  else if (U.cx.flags & DT_CABLE_LOADED) U.cx_err = DT_CX_LOADED;
  else if (U.cx.flags & DT_CABLE_ALIAS) U.cx_err = DT_CX_LONG;
  else if (U.cx.flags & DT_CABLE_SHORT) U.cx_err = DT_CX_SHORTED;
  else U.cx_step = 2;
  dt_cx_restore();
}
static void dt_cx_short(void) {
  U.cx_busy = 1; U.cx_err = 0;
  dt_render();
  dt_cable_t c;
  float z = dt_coaxtest_z0(&c);
  if (z < 0) U.cx_err = DT_CX_NOSHORT;
  else { U.cx_z0 = z; U.cx_step = 3; }
  dt_cx_restore();
}
// A measured VF that Cable Check can keep (0.30 to 0.99)
static bool dt_cx_vf_ok(void) {
  float lm = dt_cx_len_m();
  if (lm <= 0 || U.cx.delay <= 0 || U.cx_step != 3) return false;
  int hh = (int)(200.0f * lm / (DT_C_MPS * U.cx.delay) + 0.5f);
  return hh >= DT_VF_MIN && hh <= 99;
}
static void dt_cx_use_vf(void) {
  float lm = dt_cx_len_m();
  if (lm <= 0 || U.cx.delay <= 0) return;
  int hh = (int)(200.0f * lm / (DT_C_MPS * U.cx.delay) + 0.5f);
  if (hh < DT_VF_MIN || hh > 99) return;
  dt_vf_save(hh);
  dt_go(V_CABLE, 0);
}

static void dt_open_check(void);
static void dt_back(void) {
  switch (U.view) {
    // Through dt_open_check(): Calibrate (or a band sent there for want of one) leaves another
    // range swept, and Antenna Check must not show it under this band's name. With no band
    // chosen yet (a first start), the band list, as Antenna Check in this menu opens
    case V_MENU:      if (dt_band >= 0) dt_open_check(); else dt_go(V_GROUPS, 0); break;
    case V_CHECK:     dt_go(V_MENU, M_CHECK); break;
    case V_MULTI:     dt_go(V_MENU, M_MULTI); break;
    case V_GROUPS:    dt_go(dt_band >= 0 ? V_CHECK : V_MENU, 0); break;
    case V_BANDS:     dt_go(V_GROUPS, U.group); break;
    case V_CAL_SETUP: dt_go(V_MENU, M_CAL); break;
    // An abandoned calibration: dt_cal_begin() cleared the one in use, so load the saved one
    // again (as Lite does). Without this the menu said NEEDED and readings were uncalibrated
    // until a band was opened, though the saved calibration was untouched.
    case V_CAL_STEP:
#ifdef DT_S21
      if (U.cal_step == 3) { dt_thru_skip(); break; }   // the THRU step: its way out is SKIP, or BACK to a PORT 2 screen
#endif
      if (dt_band >= 0) dt_select_band(dt_band);
      else { int sl = dt_any_cal_slot(); if (sl >= 0) load_properties(sl); }
      dt_go(V_CAL_SETUP, U.cal_range); break;
    case V_CAL_DONE:  dt_go(V_MENU, M_CHECK); break;
    case V_SETTINGS:  dt_go(V_MENU, M_SETTINGS); break;
    case V_ABOUT:     dt_go(V_SETTINGS, S_ABOUT); break;
    case V_SAVED:     dt_go(V_MENU, M_SAVED); break;
    case V_TUNE:      dt_go(V_MENU, M_TUNE); break;
    case V_KEYPAD:
#ifdef DT_CUSTOM_RANGE
      if (U.kp_target >= 2) { dt_go(V_CUSTOM, U.kp_target - 2); break; }
#endif
      dt_go(U.kp_target ? V_CHECK : V_TUNE, 0); break;
#ifdef DT_CUSTOM_RANGE
    case V_CUSTOM:    dt_go(V_GROUPS, DT_GROUPS); break;
#endif
    case V_CHART:                                  // back to the menu it was opened from
#ifdef DT_S21
      if (U.chart == DT_CHART_LOSS) { dt_go(V_ADV, A_LOSS); break; }
#endif
      if (U.chart_adv) dt_go(V_ADV, U.chart == DT_CHART_RX ? A_RX : A_SMITH);
      else             dt_go(V_MENU, M_SWR);
      break;
#ifdef DT_S21
    case V_FILTER:    dt_go(V_ADV, A_FILTER); break;
    case V_CHOKE:     dt_go(V_ADV, A_CHOKE); break;
#endif
    case V_ADV:       dt_go(V_MENU, M_ADV); break;
    case V_CABLE:
      if (U.vf_edit) { U.vf_edit = 0; U.vf_err = 0; U.dirty = true; break; }
      if (U.cab_pick) { dt_coax_close(); break; }
      dt_go(V_MENU, M_CABLE); break;
    case V_CABLE_TBL: dt_go(V_CABLE, 0); break;
    case V_HELP:      dt_go(U.help_from, U.help_sel); break;
    case V_COAXT:
      if (U.cx_step == 1 || U.cx_step == 2) { U.cx_step--; U.cx_err = 0; U.dirty = true; break; }
      dt_go(V_ADV, A_COAXT); break;
  }
}

// SWR, Smith or R/X chart of the band in use (pick one first if there is none)
static void dt_chart_open(int chart) {
  U.chart = chart; U.mk_set = 0;
  if (dt_band < 0) { dt_go(V_GROUPS, 0); return; }
  dt_select_band(dt_band);
  U.have = false;
  dt_go(V_CHART, 0);
}

static void dt_open_check(void) {
  if (dt_band >= 0) dt_select_band(dt_band);       // reloads the best calibration for the band
  else dt_enter();
  dt_go(V_CHECK, 0);
}

static void dt_open_band(int b) {
  U.cmp_seq = 0;
  if (dt_band_cal_slot(b) < 0) {                   // no calibration covers it: calibrate first
    dt_band = b;
    int sel = DT_CAL_SEL_BAND;
    for (int i = 0; i < DT_CAL_WIDE; i++)
      if (dt_band_lo(b) >= dt_cal_ranges[i].lo && dt_band_hi(b) <= dt_cal_ranges[i].hi) { sel = i; break; }
    dt_go(V_CAL_SETUP, sel);
  } else {
    dt_select_band(b);
    dt_go(V_CHECK, 0);
  }
  if (DT_BAND_NUM != dt_band_cfg(b)) { DT_SET_BAND(dt_band_cfg(b)); dt_save_config(); }   // power up on this band next time
}

// BAND up / down on Antenna Check: the next band above or below this one, by
// frequency. A band with no calibration still opens, showing NO CAL and a CAL key. The amateur bands (HF and VHF/UHF) are one chain, so 10m
// steps up to 6m; LoRa and the other services each step among themselves.
static int dt_band_step_target(int dir) {
  if (dt_band < 0) return -1;
  int first, end;
#ifdef DT_CUSTOM_RANGE
  // From the custom range the arrows go to the amateur band above or below it; BAND brings it back
  if (dt_band == DT_BAND_CUSTOM)        { first = DT_BAND_HF_FIRST;   end = DT_BAND_LORA_FIRST; }
  else
#endif
  if (dt_band < DT_BAND_LORA_FIRST)     { first = DT_BAND_HF_FIRST;   end = DT_BAND_LORA_FIRST; }
  else if (dt_band < DT_BAND_SVC_FIRST) { first = DT_BAND_LORA_FIRST; end = DT_BAND_SVC_FIRST; }
  else                                  { first = DT_BAND_SVC_FIRST;  end = DT_BAND_COUNT; }
  freq_t cur = dt_band_lo(dt_band);
  int best = -1;
  for (int b = first; b < end; b++) {
    freq_t f = dt_band_lo(b);
    if (dir > 0 ? f <= cur : f >= cur) continue;
    if (best >= 0 && (dir > 0 ? f >= dt_band_lo(best) : f <= dt_band_lo(best))) continue;
    best = b;
  }
  return best;
}

static void dt_band_step(int dir) {
  int b = dt_band_step_target(dir);
  if (b < 0) return;                               // already at the end
  U.cmp_seq = 0;
  U.have = false;                                  // old band's sweep is not this band's
  dt_select_band(b);
  U.band_save = 1;                                 // remembered for power-up once it has settled
  U.band_time = chVTGetSystemTimeX();
  U.dirty = true;
}

// Antenna Check on a saved result's band, with the saved curve under the live one
static void dt_saved_compare(int i) {
  if (i >= dt_saved_count()) return;
  const dt_saved_t *r = &DT_SAVED_AREA[i];
#ifdef DT_CUSTOM_RANGE
  if (r->band == DT_SAVED_BAND_CUSTOM) {           // saved on a typed range: that range becomes the custom range again
    uint16_t seq = r->seq;
    freq_t f0 = r->f0, f1 = r->f1;                 // (kept: setting the range rewrites the page r points into)
    if (!dt_custom_ok(f0, f1)) return;
    dt_custom_set(f0, f1);
    dt_open_band(DT_BAND_CUSTOM);
    if (U.view == V_CHECK) U.cmp_seq = seq;
    return;
  }
#endif
  dt_open_band(r->band);
  if (U.view == V_CHECK) U.cmp_seq = r->seq;      // not when the band still needs calibrating
}

//------------------------------------------------------------------------------
// SD card: every calibration slot as DIPSTICK/SLOTn.CAL (the same format as the
// NanoVNA-D's SAVE CAL, so stock firmware can load them too). The card's file
// buffers live in spi_buffer, so nothing is drawn while a file is open.
//------------------------------------------------------------------------------
#ifdef __USE_SD_CARD__
static void dt_sd_name(char *n, int id) { strcpy(n, "DIPSTICK/SLOT0.CAL"); n[13] = '0' + id; }

// Returns the number of slots written, or -1 with no card
static int dt_sd_backup(void) {
  char name[20];
  if (f_mount(fs_volume, "", 1) != FR_OK) return -1;
  f_mkdir("DIPSTICK");                             // fine if it is already there
  int n = 0;
  for (int id = 0; id < SAVEAREA_MAX; id++) {
    const properties_t *p = get_properties(id);
    dt_sd_name(name, id);
    if (!p) { f_unlink(name); continue; }          // empty slot: no stale file
    UINT w = 0;
    if (f_open(fs_file, name, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) continue;
    f_write(fs_file, p, sizeof(properties_t), &w);
    if (f_close(fs_file) == FR_OK && w == sizeof(properties_t)) n++;
  }
  DT_LOG("sd backup %d", n);
  return n;
}

// Each valid DIPSTICK/SLOTn.CAL goes back into slot n; mark != 0 labels them.
// Returns the number restored, or -1 with no card
static int dt_sd_restore(uint8_t mark) {
  char name[20];
  if (f_mount(fs_volume, "", 1) != FR_OK) return -1;
  int n = 0;
  for (int id = 0; id < SAVEAREA_MAX; id++) {
    UINT r = 0;
    dt_sd_name(name, id);
    if (f_open(fs_file, name, FA_READ) != FR_OK) continue;
    bool ok = f_size(fs_file) == sizeof(properties_t) &&
              f_read(fs_file, &current_props, sizeof(properties_t), &r) == FR_OK && r == sizeof(properties_t);
    f_close(fs_file);
    ok = ok && current_props.magic == PROPERTIES_MAGIC &&
         dt_old_checksum((const uint32_t *)&current_props, sizeof(properties_t) - 4) == current_props.checksum &&
         (current_props._cal_status & CALSTAT_APPLY) && current_props._cal_sweep_points >= 2 &&
         current_props._cal_sweep_points <= SWEEP_POINTS_MAX;
    DT_LOG("sd restore %d: %s", id, ok ? "ok" : "skip");
    if (!ok) continue;
    if (mark) current_props._reserved = mark;
    caldata_save(id);
    n++;
  }
  // Back to a calibration that matches what is on screen
  if (dt_band >= 0) dt_select_band(dt_band);
  else { int sl = dt_any_cal_slot(); if (sl >= 0) load_properties(sl); }
  return n;
}
#else
static int dt_sd_backup(void) { return -1; }
static int dt_sd_restore(uint8_t mark) { (void)mark; return -1; }
#endif

static void dt_sd_result(int n, const char *what) {
  #ifdef DT_CJK
static char msg[24];
#else
static char msg[16];
#endif
  if (n < 0) { U.sd_msg = CN("no card", "无卡"); return; }
  char *p = dt_fmt_uint(msg, n); strcpy(p, what);
  U.sd_msg = msg;
}

//------------------------------------------------------------------------------
// Tune mode
//------------------------------------------------------------------------------
static void dt_tune_apply(void) {
  U.tune_cal = dt_tune_set(U.tune_f);
  U.tune_have = 0; U.tune_best = 0;               // a new frequency starts a new best
  U.dirty = true;
}

static void dt_tune_open(void) {
  freq_t f = 14200000;
  if (dt_band >= 0) {
    f = dt_target_freq ? dt_target_freq : dt_band_center(dt_band);
    if (U.have && (U.res.flags & DTM_VALID) && !(U.res.flags & DTM_OPEN) &&
        U.res.f_dip >= frequency0 && U.res.f_dip <= frequency1) f = U.res.f_dip;   // start at the dip
  }
  U.tune_step = f >= 100000000 ? 3 : 2;            // 100 kHz on VHF and up, else 10 kHz
  freq_t st = dt_tune_steps[U.tune_step];
  U.tune_f = (f + st / 2) / st * st;
  dt_enter();
  dt_tune_reset();
  dt_tune_apply();
  dt_go(V_TUNE, 0);
}

static void dt_tune_move(int dir) {
  freq_t st = dt_tune_steps[U.tune_step], f = U.tune_f;
  if (dir > 0 && f + st <= FREQUENCY_MAX) f += st;
  if (dir < 0 && f >= FREQUENCY_MIN + st) f -= st;
  if (f != U.tune_f) { U.tune_f = f; dt_tune_apply(); }
}

// Back to a full sweep: the band in use, or the first calibration
static void dt_tune_leave(void) {
  set_sweep_points(SWEEP_POINTS_MAX);
  if (dt_band >= 0) dt_select_band(dt_band);
  else { int s = dt_any_cal_slot(); if (s >= 0) load_properties(s); }
}

// Frequency keypad: digits and one decimal point, then kHz or MHz
static void dt_kp_open(void) {
  U.kp[0] = 0; U.kp_err = NULL; U.kp_target = 0;
  dt_go(V_KEYPAD, 0);
}
// The same keypad from Antenna Check: the typed frequency becomes the TARGET (issue #68)
static void dt_kp_open_target(void) {
  U.kp[0] = 0; U.kp_err = NULL; U.kp_target = 1;
  dt_go(V_KEYPAD, 0);
}

static void dt_kp_press(char c) {
  int n = strlen(U.kp);
  U.kp_err = NULL;
  if (c == '<') { if (n) U.kp[n - 1] = 0; }
  else if (c == '.' ? !strchr(U.kp, '.') && n < DT_KP_LEN : n < DT_KP_LEN) { U.kp[n] = c; U.kp[n + 1] = 0; }
  U.dirty = true;
}

// Typed text times unit (1000 or 1000000) in Hz, 0 if empty or too big
static freq_t dt_kp_value(uint32_t unit) {
  uint64_t whole = 0, frac = 0, div = 1;
  bool point = false, digits = false;
  for (const char *s = U.kp; *s; s++) {
    if (*s == '.') { point = true; continue; }
    digits = true;
    if (!point) whole = whole * 10 + (*s - '0');
    else if (div < 1000000) { frac = frac * 10 + (*s - '0'); div *= 10; }
    if (whole > 100000000ULL) return 0;
  }
  if (!digits) return 0;
  uint64_t hz = whole * unit + frac * unit / div;
  return hz > 0xFFFFFFFFULL ? 0 : (freq_t)hz;
}

#if !defined(DT_V2) || defined(DT_CUSTOM_RANGE)   // the H4, and a port that has the custom range (its number pad uses it)
// What was typed is under 10 kHz. dt_kp_value() gives 0 for a number too big to hold and for a
// typed zero alike, and the zero used to be called "too high".
static bool dt_kp_low(freq_t f) {
  if (f) return f < DT_KP_MIN;
  for (const char *s = U.kp; *s; s++) if (*s > '0') return false;
  return true;
}
#endif
#ifdef DT_V2
#define DT_KP_TOO_HIGH CN("Too high for this unit", "超出本机上限")
#else
#define DT_KP_TOO_HIGH CN("Too high for the H4", "超出 H4 上限")
#endif

#ifdef DT_CUSTOM_RANGE
// A TARGET typed outside the sweep on screen (DT-2.0): Antenna Check goes there instead of
// refusing it. To the band it belongs to (inside its edges, or the half band each side that is
// swept with it), the nearest if two reach it; with no band there, to a custom range 5% either
// side of it. With no calibration for that, Calibrate opens, as for any band.
static void dt_goto_freq(freq_t f) {
  int best = -1;
  freq_t bd = 0;
  for (int b = 0; b < DT_BAND_COUNT; b++) {
    freq_t lo = dt_band_lo(b), hi = dt_band_hi(b), d = f < lo ? lo - f : f > hi ? f - hi : 0;
    if (d <= (hi - lo) / 2 && (best < 0 || d < bd)) { best = b; bd = d; }
  }
  if (best < 0) {
    freq_t lo = f - f / 20, hi = f + f / 20;
    lo -= lo % 1000; hi += 999; hi -= hi % 1000;   // whole kHz, as the Custom range screen shows them
    if (lo < DT_KP_MIN) lo = DT_KP_MIN;
    if (hi > FREQUENCY_MAX) hi = FREQUENCY_MAX;
    if (hi - lo < DT_CUSTOM_MIN_SPAN) hi = lo + DT_CUSTOM_MIN_SPAN;
    dt_custom_set(lo, hi);
    best = DT_BAND_CUSTOM;
  }
  U.have = false;                                  // what was swept before is not this
  dt_open_band(best);
  if (U.view == V_CHECK) dt_target_freq = f;       // (not while it waits for a calibration)
}
#endif

static void dt_kp_enter(uint32_t unit) {
  freq_t f = dt_kp_value(unit);
#ifdef DT_CUSTOM_RANGE
  if (U.kp_target >= 2) {                          // Custom range: its start (2) or its end (3)
    uint8_t row = (uint8_t)(U.kp_target - 2);
    if (!U.kp[0]) { dt_go(V_CUSTOM, row); return; }   // nothing typed: back unchanged
    if (f < DT_KP_MIN || f > FREQUENCY_MAX) {
#ifdef DT_V2
      U.kp_err = f && f < DT_KP_MIN ? CN("Too low: 10 kHz or more", "过低：至少 10 kHz") : CN("Too high for this unit", "超出本机上限");
#else
      U.kp_err = dt_kp_low(f) ? CN("Too low: 10 kHz or more", "过低：至少 10 kHz") : CN("Too high for the H4", "超出 H4 上限");
#endif
      U.dirty = true;
      return;
    }
    if (row) U.cu_hi = f; else U.cu_lo = f;
    U.cu_err = 0;
    dt_go(V_CUSTOM, row + 1);                      // from the start on to the end, from the end to Use this range
    return;
  }
#endif
  if (U.kp_target) {                               // Antenna Check's TARGET: anywhere in the sweep on screen
    if (!U.kp[0]) { dt_go(V_CHECK, 0); return; }   // nothing typed: back unchanged
#ifdef DT_CUSTOM_RANGE
    if (f < DT_KP_MIN || f > FREQUENCY_MAX) { U.kp_err = dt_kp_low(f) ? CN("Too low: 10 kHz or more", "过低：至少 10 kHz") : DT_KP_TOO_HIGH; U.dirty = true; return; }
    if (f < frequency0 || f > frequency1) { dt_goto_freq(f); return; }
#else
    if (f < frequency0 || f > frequency1) { U.kp_err = CN("Outside this band's sweep", "超出此波段扫描范围"); U.dirty = true; return; }
#endif
    dt_target_freq = f;
    dt_go(V_CHECK, 0);
    return;
  }
  if (!U.kp[0]) { dt_go(V_TUNE, 0); return; }      // nothing typed: back unchanged
  if (f < DT_KP_MIN || f > FREQUENCY_MAX) {
#ifdef DT_V2
    U.kp_err = f && f < DT_KP_MIN ? CN("Too low: 10 kHz or more", "过低：至少 10 kHz") : CN("Too high for this unit", "超出本机上限");
#else
    U.kp_err = dt_kp_low(f) ? CN("Too low: 10 kHz or more", "过低：至少 10 kHz") : CN("Too high for the H4", "超出 H4 上限");
#endif
    U.dirty = true;
    return;
  }
  U.tune_f = f;
  while (U.tune_step > 0 && dt_tune_steps[U.tune_step] > f / 10) U.tune_step--;   // a step that fits
  dt_go(V_TUNE, 0);
  dt_tune_apply();
}

#ifdef DT_CUSTOM_RANGE
// BANDS > Custom range: the start and the end as rows to type, then "Use this range"
static void dt_custom_open(void) {
  U.cu_lo = dt_custom_lo; U.cu_hi = dt_custom_hi; U.cu_err = 0;
  dt_go(V_CUSTOM, dt_custom_hi ? 2 : 0);           // one is there already: a push opens it as it is
}
static void dt_kp_open_custom(uint8_t row) {       // 0 the start, 1 the end
  U.kp[0] = 0; U.kp_err = NULL; U.kp_target = (uint8_t)(2 + row);
  dt_go(V_KEYPAD, 0);
}
static void dt_custom_use(void) {
  U.cu_err = !U.cu_lo || !U.cu_hi ? 1 : U.cu_hi <= U.cu_lo ? 2 : U.cu_hi - U.cu_lo < DT_CUSTOM_MIN_SPAN ? 3 : 0;
  if (U.cu_err) { U.dirty = true; return; }
  dt_custom_set(U.cu_lo, U.cu_hi);
  U.have = false;                                  // what was swept before is not this range
  dt_open_band(DT_BAND_CUSTOM);                    // Antenna Check, or Calibrate when nothing covers the range
}
#endif

// Wait until nothing touches the screen
static void dt_touch_wait_up(void) {
  while (touch_check() != EVT_TOUCH_NONE) chThdSleepMilliseconds(10);
}
// After a tap has been handled. A console command waiting for this thread ends the wait: with a
// touch sent over USB, the `release` that lifts it may be queued behind that command (issue #93).
// Nothing acts on a touch that is still down, only on a new press, so leaving early is safe.
// For the same reason the wait gives up after 2 seconds: a panel that reads pressed for good
// (stuck, or squeezed by its case) no longer freezes the screen, and the jog keeps working
// (suggested by Specter242, pull request #37).
#define DT_TOUCH_WAIT_TICKS 200   // x 10 ms
static void dt_touch_wait_up_or_cmd(void) {
  for (int t = 0; t < DT_TOUCH_WAIT_TICKS && touch_check() != EVT_TOUCH_NONE && !dt_console_waiting(); t++)
    chThdSleepMilliseconds(10);
}

static void dt_touch_calibrate(void) {
  // Started by a tap, the finger is still on the row: let it lift first, or the
  // routine takes that same tap as its first point and shows only the second
  // (issue #19)
  dt_touch_wait_up();
  ui_touch_cal_exec();    // turns the screen to landscape and back (ui.c)
}

static void dt_select(void) {
  switch (U.view) {
  case V_HELP: dt_back(); break;
  case V_CABLE_TBL: dt_back(); break;
  case V_MENU:
    switch (U.sel) {
      case M_CHECK:    if (dt_band >= 0) dt_open_check(); else dt_go(V_GROUPS, 0); break;
      case M_MULTI:    dt_multi_reset(); dt_go(V_MULTI, 0); dt_multi_scan(); break;
      case M_TUNE:     dt_tune_open(); break;
      case M_CABLE:    dt_go(V_CABLE, 0); break;
      case M_SAVED:    U.del_armed = 0; { int n = dt_saved_count(); dt_go(V_SAVED, n ? n - 1 : 0); } break;
      case M_CAL:      dt_go(V_CAL_SETUP, 0); break;
      case M_SETTINGS: dt_go(V_SETTINGS, 0); break;
      case M_SWR:      U.chart_adv = 0; dt_chart_open(DT_CHART_SWR); break;
      case M_ADV:      dt_go(V_ADV, 0); break;
    }
    break;
  case V_ADV:
    if (U.sel == A_COAXT) { U.cx_step = 0; U.cx_err = 0; if (!U.cx_lstep) U.cx_lstep = 1; dt_go(V_COAXT, 0); }
    else if (U.sel < A_COAXT) { U.chart_adv = 1; dt_chart_open(DT_CHART_SMITH + U.sel - A_SMITH); }
#ifdef DT_S21
    else if (U.sel == A_LOSS)   dt_s21_open(V_CHART);
    else if (U.sel == A_FILTER) dt_s21_open(V_FILTER);
    else if (U.sel == A_CHOKE)  dt_s21_open(V_CHOKE);
#endif
    break;
#ifdef DT_S21
  case V_FILTER:                                   // jog push: the main key
    if (U.fl_busy) break;
    if (U.s21_need) dt_s21_fix(V_FILTER); else dt_filter_measure();
    break;
  case V_CHOKE:                                    // a band's row: Loss / Gain there, wide
    if (U.multi_busy || U.s21_need || U.sel >= U.multi_n) break;
#ifdef DT_CHOKE_JIG
    if (U.ck_step) break;
#endif
    dt_select_band(DT_CHOKE_FIRST + U.sel);
    U.s21_wide = 1;
    dt_s21_open(V_CHART);
    break;
#endif
  case V_MULTI:
    if (U.sel < U.multi_n) dt_open_band(dt_groups[U.multi_group].first + U.sel);
    break;
#ifdef DT_CUSTOM_RANGE
  case V_CUSTOM:
    if (U.sel < 2) dt_kp_open_custom(U.sel);
    else dt_custom_use();
    break;
#endif
  case V_GROUPS: {
#ifdef DT_CUSTOM_RANGE
    if (U.sel == DT_GROUPS) { dt_custom_open(); break; }
#endif
    U.group = U.sel;
    int sel = 0;
    if (dt_band >= dt_groups[U.group].first && dt_band < dt_groups[U.group].first + dt_groups[U.group].count)
      sel = dt_band - dt_groups[U.group].first;
    dt_go(V_BANDS, sel);
    break;
  }
  case V_BANDS:     dt_open_band(dt_groups[U.group].first + U.sel); break;
  case V_CAL_SETUP:
#ifdef DT_CAL_MANAGE
    U.clr_armed = 0;
#endif
    dt_cal_start(U.sel); break;
  case V_CAL_STEP:  if (!U.cal_busy) dt_cal_measure(); break;
  case V_CAL_DONE:  dt_open_check(); break;
  case V_SETTINGS:
    switch (U.sel) {
      case S_THEME:  DT_CFG_THEME = (DT_CFG_THEME & 0xF0) | ((DT_THEME_IDX + 1) % DT_THEME_COUNT); break;
      case S_BRIGHT: config._brightness = config._brightness >= 100 ? 25 : config._brightness + 25 - config._brightness % 25;
#ifdef __LCD_BRIGHTNESS__
                     lcd_setBrightness(config._brightness);
#endif
                     break;
      case S_SCREEN: DT_CFG_FLAGS ^= DT_FLAG_ROT_ALT; dt_apply_rotation(); break;
      case S_JOG:    DT_CFG_FLAGS ^= DT_FLAG_JOG_REV; break;
      case S_TOUCH:  dt_touch_calibrate(); break;
      case S_REF:    DT_CFG_FLAGS ^= DT_FLAG_Z75; break;
      case S_ITU: {
        int r = dt_itu >= DT_ITU_R3 ? DT_ITU_R1 : dt_itu + 1;
        dt_itu_store(r);
        dt_itu_apply(r);
        if (dt_band >= 0) dt_select_band(dt_band);   // refresh sweep to the region's band edges
        break;
      }
      case S_GEN:    if (++config._band_mode >= 3) config._band_mode = 0;
                     si5351_set_band_mode(config._band_mode); break;
      case S_DFU:
        if (!U.dfu_armed) { U.dfu_armed = 1; U.dirty = true; return; }   // first press asks
#ifdef __DFU_SOFTWARE_MODE__
        ui_enter_dfu();
#endif
        return;
      case S_BACKUP:  U.sd_armed = 0; dt_sd_result(dt_sd_backup(), CN(" saved", " 已保存")); U.dirty = true; return;
      case S_RESTORE:
        if (!U.sd_armed) { U.sd_armed = 1; U.sd_msg = NULL; U.dirty = true; return; }   // first press asks
        U.sd_armed = 0; dt_sd_result(dt_sd_restore(0), CN(" restored", " 已恢复")); U.dirty = true; return;
      case S_ABOUT:  dt_go(V_ABOUT, 0); return;
    }
    dt_save_config();
    U.dirty = true;
    break;
  case V_ABOUT: dt_back(); break;
  case V_SAVED: dt_saved_compare(U.sel); break;
  case V_TUNE:  U.tune_step = (U.tune_step + 1) % DT_TUNE_STEPS; U.dirty = true; break;   // jog push: next step
  case V_CHART:
#ifdef DT_S21
    if (U.chart == DT_CHART_LOSS) {                // jog push: the band, or wide
      if (!U.s21_need) { U.s21_wide ^= 1; U.mk_set = 0; dt_s21_setup(); }
      break;
    }
#endif
    U.chart = (U.chart + 1) % DT_CHART_COUNT; U.dirty = true; break;          // jog push: next chart
  case V_CABLE:
    if (U.vf_edit) dt_vf_fire(U.vf_key);
    else if (U.cab_pick) dt_coax_choose(U.cab_pick_sel);
    else dt_cable_measure();
    break;
  case V_KEYPAD: dt_kp_enter(1000000); break;      // jog push: MHz
  case V_COAXT:                                    // jog push: the main key
    if (U.cx_busy) break;
    if (U.cx_step == 0) { U.cx_step = 1; U.dirty = true; }
    else if (U.cx_step == 1) dt_cx_open();
    else if (U.cx_step == 2) dt_cx_short();
    else dt_back();
    break;
  }
}

// Where the jog sets a value rather than moving through a list: a frequency, a marker, a
// length or a custom velocity factor. dt_move() takes +1 as both "down the list" and "more",
// which made the wheel that moves a list up lower a value (issue #315). On these screens the
// jog's direction is turned round, so rolling the wheel up moves a list up and a value up.
// The keys (-, +, UP, DOWN) call dt_move() directly and are not affected.
static bool dt_jog_sets_value(void) {
  switch (U.view) {
  case V_TUNE: case V_CHECK: case V_CHART: return true;
  case V_COAXT: return U.cx_step == 0;
  case V_CABLE: return !U.vf_edit && !U.cab_pick && dt_vf_on();
  default: return false;
  }
}

static void dt_move(int dir) {
  if (U.view == V_TUNE) { dt_tune_move(dir); return; }
  if (U.view == V_COAXT) {                         // jog sets the real length
    if (U.cx_step != 0) return;
    int v = U.cx_len10 + (dir > 0 ? 1 : -1) * dt_cx_steps[U.cx_lstep % 3];
    if (v < 0) v = 0;
    if (v > 9999) v = 9999;
    U.cx_len10 = (int16_t)v; U.dirty = true;
    return;
  }
  if (U.view == V_CABLE && U.vf_edit) {            // jog walks the keypad; push activates the key
    U.vf_key = (uint8_t)((U.vf_key + 12 + (dir > 0 ? 1 : -1)) % 12);
    U.dirty = true;
    return;
  }
  if (U.view == V_CABLE && U.cab_pick) {           // jog moves the highlight; SELECT saves it
    U.cab_pick_sel = (U.cab_pick_sel + DT_COAX_COUNT + (dir > 0 ? 1 : -1)) % DT_COAX_COUNT;
    U.dirty = true;
    return;
  }
  if (U.view == V_CABLE && dt_vf_on()) { dt_vf_nudge(dir); return; }   // don't wipe a typed VF by stepping cables
  if (U.view == V_CABLE) {                         // list closed: jog still steps the coax type
    int c = (DT_COAX_IDX + (dir > 0 ? 1 : DT_COAX_COUNT - 1)) % DT_COAX_COUNT;
    dt_coax_set(c);
    U.dirty = true;
    return;
  }
#if DT_SMALL
  if (U.view == V_HELP) {                          // 2.8": jog turns the help pages
    int p = U.sel + dir, n = dt_help_pages(dt_help_text(U.help_from));
    if (p >= 0 && p < n) { U.sel = (uint8_t)p; U.dirty = true; }
    return;
  }
#endif
  if (U.view == V_CHART) {                         // jog moves the marker
    int mk = U.mk + dir;
    if (mk >= 0 && mk < DT_CHART_MAX) U.mk = mk;
    U.mk_set = 1; U.dirty = true;
    return;
  }
  if (U.view == V_CHECK) {                         // jog nudges the target frequency
    freq_t span = dt_band >= 0 ? dt_band_hi(dt_band) - dt_band_lo(dt_band) : frequency1 - frequency0;
    freq_t step = span / 50 ? span / 50 : 1;
    freq_t t = dt_target_freq ? dt_target_freq : get_sweep_frequency(ST_CENTER);
    if (dir > 0 && t + step <= frequency1) t += step;
    if (dir < 0 && t >= frequency0 + step) t -= step;
    dt_target_freq = t;
    U.dirty = true;
    return;
  }
  int n = dt_list_len();
  if (!n) return;
  U.del_armed = 0; U.sd_armed = 0; U.sd_msg = NULL; U.dfu_armed = 0; U.cal_armed = 0;
#ifdef DT_CAL_MANAGE
  U.clr_armed = 0;
#endif
  U.sel = (U.sel + n + (dir > 0 ? 1 : -1)) % n;
  U.dirty = true;
}

// Soft key k pressed on the current view
static void dt_key(int k) {
  switch (U.view) {
  case V_CHECK:                                    // MENU, down, BAND or CLEAR, up, SAVE or CAL
    if (k == 0) dt_go(V_MENU, M_CHECK);
    if (k == 1) dt_band_step(-1);
    if (k == 2) {
      if (U.cmp_seq) { U.cmp_seq = 0; U.dirty = true; }   // CLEAR the saved curve
      else dt_go(V_GROUPS, 0);
    }
    if (k == 3) dt_band_step(1);
    if (k == 4) {
      if (!dt_cal_ok()) {                           // CAL: calibrate this band's range
        int sel = dt_band >= 0 ? DT_CAL_SEL_BAND : 0;
        for (int i = 0; dt_band >= 0 && i < DT_CAL_WIDE; i++)
          if (dt_band_lo(dt_band) >= dt_cal_ranges[i].lo && dt_band_hi(dt_band) <= dt_cal_ranges[i].hi) { sel = i; break; }
        dt_go(V_CAL_SETUP, sel);
      } else {                                      // SAVE, then show it in the list
        int i = dt_saved_add();
        if (i >= 0) { U.del_armed = 0; dt_go(V_SAVED, i); }
      }
    }
    break;
  case V_MULTI:
    if (U.multi_busy) break;
    if (k == 0) dt_back();
    if (k == 1) { U.multi_group = (U.multi_group + 1) % DT_GROUPS; dt_multi_reset(); U.sel = 0; U.dirty = true; dt_multi_scan(); }
    if (k == 2) dt_multi_scan();
    if (k == 3) dt_select();
    break;
#ifdef DT_CAL_MANAGE
  case V_CAL_SETUP:                                // MENU, UP, DOWN, START; on a row calibrated here: ..., CLEAR, START
    if (k == 0) dt_back();
    else if (k == 1 || k == 2) dt_move(k == 1 ? -1 : 1);
    else if (k == 3 && !U.cal_armed && dt_cal_row_slot(U.sel) >= 0) dt_cal_clear();
    else dt_select();
    break;
#endif
  case V_CAL_STEP:
    if (U.cal_busy) break;
#ifdef DT_S21
    if (U.cal_step == 3) { if (k == 0) dt_thru_skip(); else dt_thru_measure(); break; }   // SKIP, MEASURE
#endif
    if (k == 0) dt_back();
    else if (U.cal_warn == 5) dt_cal_redo_open();
    else if (U.cal_warn && k == 1) dt_cal_advance();
    else if (U.cal_warn == 4) dt_cal_redo_open();
    else dt_cal_measure();
    break;
  case V_CAL_DONE:
    if (k == 0) dt_go(V_MENU, M_CHECK);
    if (k == 1) dt_cal_begin(U.cal_range);
    if (k == 2) dt_open_check();
    break;
  case V_ABOUT:
    dt_back();
    break;
  case V_SAVED:
    if (!dt_saved_count() || k == 0) { dt_back(); break; }
    if (k == 1) {
      if (!U.del_armed) U.del_armed = 1;            // first press asks, second deletes
      else {
        U.del_armed = 0;
        dt_saved_delete(U.sel);
        int n = dt_saved_count();
        if (U.sel >= n) U.sel = n ? n - 1 : 0;
      }
      U.dirty = true;
    }
    if (k == 2) dt_saved_compare(U.sel);
    break;
  case V_TUNE:
    if (k == 0) dt_go(V_MENU, M_TUNE);
    if (k == 1) { U.tune_step = (U.tune_step + 1) % DT_TUNE_STEPS; U.dirty = true; }
    if (k == 2) dt_tune_move(-1);
    if (k == 3) dt_tune_move(1);
    if (k == 4) dt_kp_open();
    break;
#ifdef DT_S21
  case V_FILTER:                                   // BACK, CHART, MEASURE (or BACK and THRU / CAL)
    if (U.fl_busy) break;
    if (k == 0) dt_back();
    else if (U.s21_need) dt_s21_fix(V_FILTER);
    else if (k == 1) { U.s21_wide = 1; dt_s21_open(V_CHART); }
    else dt_filter_measure();
    break;
  case V_CHOKE:                                    // BACK, UP, DOWN, MEASURE (or BACK and THRU / CAL)
    if (U.multi_busy) break;
#ifdef DT_CHOKE_JIG
    if (U.ck_step && !U.s21_need) {                // reading the leads: BACK gives it up, MEASURE takes the step
      if (k == 0) { U.ck_step = U.ck_jig = U.ck_err = 0; U.dirty = true; }
      else if (k == 1) dt_choke_leads();
      break;
    }
#endif
    if (k == 0) dt_back();
    else if (k < 3) dt_move(k == 1 ? -1 : 1);
    else if (U.s21_need) dt_s21_fix(V_CHOKE);
#ifdef DT_CHOKE_JIG
    else if (U.sel >= DT_CHOKE_HF && !U.ck_done) { U.ck_step = 1; U.ck_err = 0; U.dirty = true; }
    else dt_choke_measure(0);
#else
    else dt_choke_measure(0);
#endif
    break;
#endif
  case V_CHART:
#ifdef DT_S21
    if (U.chart == DT_CHART_LOSS) {                // BACK, down, up, FILTER, WIDE or BAND (or BACK and THRU / CAL)
      if (k == 0) dt_back();
      else if (U.s21_need) dt_s21_fix(V_CHART);
      else if (k == 1 || k == 2) { dt_band_step(k == 1 ? -1 : 1); U.mk_set = 0; dt_s21_setup(); }
      else if (k == 3) dt_s21_open(V_FILTER);
      else { U.s21_wide ^= 1; U.mk_set = 0; dt_s21_setup(); }
      break;
    }
#endif
    if (k == 0) dt_back();
    if (k == 1) { dt_band_step(-1); U.mk_set = 0; }
    if (k == 2) { dt_band_step(1); U.mk_set = 0; }
    if (k == 3) { U.chart = (U.chart + 1) % DT_CHART_COUNT; U.dirty = true; }
    break;
  case V_CABLE:
    if (U.cab_busy) break;
    if (U.vf_edit) {
      if (k == 0) { U.vf_edit = 0; U.vf_err = 0; U.dirty = true; }
      if (k == 1) dt_vf_commit();
      break;
    }
    if (U.cab_pick) {
      if (k == 0) dt_coax_close();
      if (k == 1) dt_vf_open();
      if (k == 2) dt_coax_choose(U.cab_pick_sel);
      break;
    }
    if (k == 0) dt_go(V_MENU, M_CABLE);
    if (k == 1) dt_coax_open();
    if (k == 2) { DT_CFG_FLAGS ^= DT_FLAG_METRES; dt_save_config(); U.dirty = true; }
    if (k == 3) dt_go(V_CABLE_TBL, 0);
    if (k == 4) dt_cable_measure();
    break;
  case V_CABLE_TBL:
    if (k == 0) dt_back();
    break;
  case V_KEYPAD:
    if (k == 0) dt_back();
#ifdef DT_CUSTOM_RANGE
    else if (U.kp_target >= 2) {                   // Custom range: BACK, kHz, MHz
      if (k == 1) dt_kp_enter(1000);
      if (k == 2) dt_kp_enter(1000000);
    }
#endif
    else if (U.kp_target) {                        // BACK, RESET, kHz, MHz
      if (k == 1) { dt_mode_apply(); dt_go(V_CHECK, 0); }
      if (k == 2) dt_kp_enter(1000);
      if (k == 3) dt_kp_enter(1000000);
    } else {                                       // BACK, kHz, MHz
      if (k == 1) dt_kp_enter(1000);
      if (k == 2) dt_kp_enter(1000000);
    }
    break;
  case V_HELP:
    if (k == 0) dt_back();
#if DT_SMALL
    if (k == 1) { U.sel = (uint8_t)((U.sel + 1) % dt_help_pages(dt_help_text(U.help_from))); U.dirty = true; }   // MORE, round to the first
#endif
    break;
  case V_COAXT:
    if (U.cx_busy) break;
    if (U.cx_step == 0) {                          // BACK, STEP, -, +, NEXT
      if (k == 0) dt_back();
      if (k == 1) { U.cx_lstep = (U.cx_lstep + 1) % 3; U.dirty = true; }
      if (k == 2) dt_move(-1);
      if (k == 3) dt_move(1);
      if (k == 4) dt_select();
    } else if (U.cx_step < 3) {
      if (k == 0) dt_back();
      if (k == 1) dt_select();
    } else {
      bool use = dt_cx_vf_ok();                    // BACK, M or FT, AGAIN, USE VF
      if (k == 0) dt_go(V_ADV, A_COAXT);
      if (k == 2) { U.cx_step = 0; U.dirty = true; }
      if (k == 1) {                                // units: keep the length the same
        float lm = dt_cx_len_m();
        DT_CFG_FLAGS ^= DT_FLAG_METRES; dt_save_config();
        float v = (DT_CFG_FLAGS & DT_FLAG_METRES) ? lm : lm * 3.28084f;
        U.cx_len10 = (int16_t)(v * 10.0f + 0.5f);
        U.dirty = true;
      }
      if (k == 3 && use) dt_cx_use_vf();
    }
    break;
  default:                                         // lists: BACK or MENU, UP, DOWN, SELECT
    if (k == 0) dt_back();
    if (k == 1) dt_move(-1);
    if (k == 2) dt_move(1);
    if (k == 3) dt_select();
    break;
  }
}

//------------------------------------------------------------------------------
// Input
//------------------------------------------------------------------------------
// Landscape touch coordinates (from the touch calibration) to portrait screen coordinates
static void dt_touch_to_portrait(int lx, int ly, int *x, int *y) {
#ifdef DT_FV2_DIMMER
  if (DT_CFG_FLAGS & DT_FLAG_ROT_ALT) { *x = ly; *y = DT_H - 1 - lx; }     // the F V2's portrait layout is 532 high
#else
  if (DT_CFG_FLAGS & DT_FLAG_ROT_ALT) { *x = ly; *y = LCD_WIDTH - 1 - lx; }
#endif
  else                                { *x = LCD_HEIGHT - 1 - ly; *y = lx; }
}

static void dt_help_open(void) {
  if (!dt_help_text(U.view)) return;
  U.help_from = U.view; U.help_sel = U.sel;
  dt_go(V_HELP, 0);
}

static void dt_touch(int lx, int ly) {
  int x, y;
  dt_touch_to_portrait(lx, ly, &x, &y);
  if (y < DT_STATUS_H && x < DT_W / 2) { dt_help_open(); return; }   // tap the title: help
  if (y >= DT_KEYS_Y) {
    dt_build_model();                              // key layout for this view
    int k = dt_key_at(&M, x);
    if (k >= 0) dt_key(k);
    return;
  }
#ifndef DT_V2
  // Calibration steps: a tap on the highlighted step measures, as MEASURE and the jog push do.
  // The row carries a "now" arrow and looks like a button; a tap on it used to do nothing, and
  // a calibration that was tapped through instead of measured was never made.
  if (U.view == V_CAL_STEP && y >= DT_CAL_ROWS_Y + U.cal_step * DT_CAL_ROW_H && y < DT_CAL_ROWS_Y + (U.cal_step + 1) * DT_CAL_ROW_H) {
    if (U.cal_busy) return;
    if (U.cal_warn == 4 || U.cal_warn == 5) dt_cal_redo_open(); else dt_cal_measure();
    return;
  }
#endif
#ifdef DT_S21
  int row_h = U.view == V_CHOKE ? DT_CHOKE_ROW_H : U.view == V_MENU || U.view == V_ADV ? DT_MENU_ROW_H : DT_LIST_ROW_H;
#else
  int row_h = U.view == V_MENU || U.view == V_ADV ? DT_MENU_ROW_H : DT_LIST_ROW_H;
#endif
  if (dt_list_len() && y >= DT_STATUS_H) {
    // A long list is drawn with tighter rows (build_list): use the same height
    // here, or taps further down the list land on the row above
    if (dt_list_len() * row_h > DT_KEYS_Y - DT_STATUS_H) row_h = (DT_KEYS_Y - DT_STATUS_H) / dt_list_len();
    int i = (y - DT_STATUS_H) / row_h;
    if (i < dt_list_len()) {
#ifndef DT_V2                                        // the H4 first; the ports get it with their next builds
      if (i != U.sel) {                              // a tap on another row: "press again" does not follow it (#228)
        U.del_armed = 0; U.sd_armed = 0; U.sd_msg = NULL; U.dfu_armed = 0; U.cal_armed = 0;
#ifdef DT_CAL_MANAGE
        U.clr_armed = 0;
#endif
      }
#endif
      U.sel = i; dt_select();
    }
    return;
  }
  if (U.view == V_ABOUT) {                       // easter egg: 5 taps on the screen
    if (U.about_taps < 5 && ++U.about_taps == 5) U.dirty = true;
    return;
  }
  if (U.view == V_CHECK && y < DT_STATUS_H + 100) dt_go(V_MENU, M_CHECK);   // tap the SWR to open the menu
  if (U.view == V_CHECK && y >= DT_CHECK_TARGET_Y && y < DT_CHECK_TARGET_Y + DT_CHECK_ROW_H) {   // tap TARGET: type it
    dt_kp_open_target();
    return;                                        // this tap is not also a key on the keypad
  }
  if (U.view == V_CHECK && y >= DT_CHECK_MODE_Y && y < DT_CHECK_MODE_Y + DT_CHECK_MODE_H) {   // tap MODE: next band-plan segment
    dt_mode_cycle(1);
    U.dirty = true;
  }
  if (U.view == V_TUNE && y < DT_STATUS_H + 100) dt_go(V_MENU, M_TUNE);
  if (U.view == V_TUNE && y >= DT_STATUS_H + 100 && y < DT_STATUS_H + 100 + DT_CHECK_ROW_H) {   // tap FREQUENCY: type it
    dt_kp_open();
    return;                                        // this tap is not also a key on the keypad (#292)
  }
  if (U.view == V_CABLE && !U.cab_busy) {
    if (U.vf_edit) {
      int vk = dt_vf_key_at(x, y);
      if (vk >= 0) dt_vf_fire(vk);
      return;
    }
    if (U.cab_pick) {
      dt_build_model();
      int hit = dt_coax_hit(&M, x, y);
      if (hit >= 0) dt_coax_choose(hit);             // tap a cable
      else if (hit < -1) dt_coax_close();            // tap the length card, or beside the box
      return;
    }
    if (y >= DT_CABLE_COAX_Y && y < DT_CABLE_COAX_Y + DT_CHECK_ROW_H) { dt_coax_open(); return; }
  }
  if (U.view == V_KEYPAD) { char c = dt_kp_key_at(x, y); if (c) dt_kp_press(c); }
  if (U.view == V_CHART) {                         // tap the chart: marker there
    dt_build_model();
    int i = dt_chart_hit(&M, x, y);
    if (i >= 0) { U.mk = i; U.mk_set = 1; U.dirty = true; }
  }
}

// Jog held up or down: keep moving until it is let go. Starts after 0.4 s,
// then about 8 steps a second, speeding up the longer it is held. The screen
// updates every step; sweeps wait until the jog is released.
#define DT_HOLD_DELAY   MS2ST(400)
static void dt_jog_hold(int d) {
  if (U.view == V_CABLE && !U.cab_pick) return;    // each saved coax or custom VF step: no repeat. The list and keypad may scroll.
  systime_t t0 = chVTGetSystemTimeX(), last = t0;
  int n = 0;
  if (U.dirty) dt_render();
  while (get_buttons() & (BUTTON_UP | BUTTON_DOWN)) {
    chThdSleepMilliseconds(10);
    systime_t now = chVTGetSystemTimeX();
    if (now - t0 < DT_HOLD_DELAY) continue;
    if (now - last < (n < 8 ? MS2ST(120) : MS2ST(60))) continue;
    last = now;
    int steps = n < 24 ? 1 : n < 48 ? 3 : 8;      // faster after 2 s, faster still after 4 s
    for (int i = 0; i < steps; i++) dt_move(d);
    n++;
    if (U.dirty) dt_render();
  }
  last_button = get_buttons();                     // the release is not a new press
  last_button_down_ticks = chVTGetSystemTimeX();
}

static void dt_ui_input(void) {
#ifdef DT_PC_MODE
  if (U.view == V_PC) {                            // keys and touch are taken and do nothing: the computer ends this screen
    if (operation_requested & OP_LEVER) {
      uint16_t status = btn_check();
      if (status & EVT_BUTTON_SINGLE_CLICK) btn_wait_release();
    }
    if ((operation_requested & OP_TOUCH) && touch_check() == EVT_TOUCH_PRESSED) dt_touch_wait_up_or_cmd();
    if (U.dirty && U.active) dt_render();
    return;
  }
#endif
  if (operation_requested & OP_LEVER) {
    uint16_t status = btn_check();
    if (status & EVT_BUTTON_SINGLE_CLICK) {
      if (btn_wait_release() == EVT_BUTTON_DOWN_LONG) dt_back();
      else if (U.view == V_CHECK) { dt_mode_cycle(1); U.dirty = true; }   // jog push: next MODE (hold or MENU: back)
      else if (U.view == V_CAL_STEP && (U.cal_warn == 4 || U.cal_warn == 5)) dt_cal_redo_open();
      else if (U.view == V_CAL_STEP && U.cal_warn) dt_cal_measure();
      else dt_select();
    }
    // The jog's UP/DOWN are for the landscape screen. Turned on its side with the
    // ports on top, rolling the wheel up sends DOWN, so swap them; the flipped
    // screen turns the H4 over and swaps them back. Settings > Jog reverses both.
    int d = (status & EVT_UP) ? 1 : (status & EVT_DOWN) ? -1 : 0;
    if (DT_CFG_FLAGS & DT_FLAG_ROT_ALT) d = -d;
    if (DT_CFG_FLAGS & DT_FLAG_JOG_REV) d = -d;
#ifndef DT_FV3
    if (d && dt_jog_sets_value()) d = -d;          // up the list = up the value (issue #315)
#endif                                             // (the V3's keys are left and right: right is up the value, issue #296)
    if (d) { dt_move(d); dt_jog_hold(d); }
  }
  if (operation_requested & OP_TOUCH) {
    int status = touch_check();
    if (status == EVT_TOUCH_PRESSED) {
      int lx, ly;
      touch_position(&lx, &ly);
      dt_touch(lx, ly);
      dt_touch_wait_up_or_cmd();   // (not "until RELEASED": a routine run by the tap may have seen the release already)
    }
  }
  if (U.dirty && U.active) dt_render();
}
#endif // __DT_UI__
