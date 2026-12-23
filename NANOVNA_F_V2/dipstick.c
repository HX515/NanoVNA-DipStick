/*
 * DipStick for the NanoVNA-F V2 (SYSJOINT, 4.3 inch, 50 kHz - 3 GHz).
 *
 * The DipStick screens and analyzer (vna_modules/dt_*.c) are the same files the
 * NanoVNA-H4 build uses. On the H4 they sit on top of NanoVNA-D. This board has
 * no NanoVNA-D port, so this file supplies the part of it that DipStick needs,
 * under the same names: sweeps, the one-port calibration, storage, keys, touch,
 * the battery reading and the screen. Board details are in hw.c and rf.c.
 *
 * The calibration maths (cal_collect, cal_done, the error terms) follows
 * NanoVNA-D's main.c, by DiSlord, from the original NanoVNA by edy555.
 *
 * No interrupts and no RTOS: one loop sweeps, reads the keys and draws.
 *
 * GPL v3 or later, same as NanoVNA-D.
 */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "hw.h"
#include "rf.h"
#include "dt_gfx.h"
#include "dt_cjk.h"
#ifdef DT_FV2_USB
#include "usb.h"
#endif

//------------------------------------------------------------------------------
// The NanoVNA-D names DipStick is written against
//------------------------------------------------------------------------------
typedef uint32_t freq_t;
typedef uint32_t systime_t;
#define SWEEP_POINTS_MAX 201
#define SWEEP_POINTS_MIN 21
#if defined(DT_FV2) && !defined(DT_FV2_REVC) && !defined(DT_F1)
#define SAVEAREA_MAX 6                      // Rev.D (second flash bank) and the V3 (hw.h): the sixth slot is the rough range's
#else
#define SAVEAREA_MAX 5                      // Rev.C: the stock firmware's settings start right after slot 4
#endif
#define TRACES_MAX 4
#define LCD_WIDTH 480                       // the layout grid on its side: touch_position() answers in this
#define LCD_HEIGHT 320
#define SPI_BUFFER_SIZE (480 * 16)          // drawing band: 16 rows of real pixels
#define FREQUENCY_MIN 50000U
#ifdef DT_F1
#define FREQUENCY_MAX 1300000000U   // original NanoVNA-F: Si5351 harmonics
#else
#define FREQUENCY_MAX 3000000000U
#endif
#define INFINITY_F INFINITY
#define vna_isinff(x) isinf(x)
#define vna_sqrtf(x) sqrtf(x)
#define vna_atan2f atan2f
#define VNA_PI 3.14159265358979323846f
#define vna_log10f_x_10(x) (10.0f * log10f(x))
#define MS2ST(ms) ((systime_t)(ms))
#define __DT_ANALYZER__
#define __DT_UI__
#if !defined(DT_FV3) && !defined(DT_F1)
#define __LCD_BRIGHTNESS__        // F V2 Rev.C and Rev.D only, so far (#166)
#endif
#define VNA_MODE(x) 0
#define DT_LOG(...) do {} while (0)

enum { ST_START, ST_STOP, ST_CENTER, ST_SPAN, ST_CW };
enum { TRC_LOGMAG = 0, TRC_SMITH = 3, TRC_SWR = 6, TRC_R = 9, TRC_X = 10 };
#define MEASURE_NONE 0
#define MEASURE_DT_ANALYZER 7
#define MEASURE_UPD_SWEEP 1
#define CAL_LOAD 0
#define CAL_OPEN 1
#define CAL_SHORT 2
#define CAL_THRU 3
#define CAL_ISOLN 4
#define ETERM_ED 0                          // directivity, kept where LOAD was read
#define ETERM_ES 1                          // source match, where OPEN was
#define ETERM_ER 2                          // reflection tracking, where SHORT was
#define ETERM_ET 3                          // transmission tracking, inverted (1 / the THRU reading), where THRU was
#define CALSTAT_LOAD  0x001
#define CALSTAT_OPEN  0x002
#define CALSTAT_SHORT 0x004
#define CALSTAT_THRU  0x008
#define CALSTAT_ISOLN 0x010
#define CALSTAT_ED    CALSTAT_LOAD
#define CALSTAT_ES    0x020
#define CALSTAT_ER    0x040
#define CALSTAT_ET    0x080
#define CALSTAT_APPLY 0x100
#define REDRAW_PLOT 0x01
#define REDRAW_ALL  0x02
#define REDRAW_BATTERY 0x04
#define UI_NORMAL 0
#define OP_NONE  0
#define OP_LEVER 1
#define OP_TOUCH 2
#define EVT_BUTTON_SINGLE_CLICK 0x01
#define EVT_BUTTON_DOWN_LONG    0x04
#define EVT_UP   0x10
#define EVT_DOWN 0x20
#define EVT_TOUCH_NONE     0
#define EVT_TOUCH_DOWN     1
#define EVT_TOUCH_PRESSED  2
#define EVT_TOUCH_RELEASED 3
#define BUTTON_UP   1
#define BUTTON_DOWN 2
#define BUTTON_PUSH 4

// Bands, modes and results: as in nanovna.h
typedef struct { freq_t lo, hi; const char *name; } dt_band_t;
#define DT_BAND_COUNT     26   // with ADS-B 978 and 1090
// "Custom range", a band whose edges the user types, as on the H4 in DT-2.0 (first on the F V2 in V0.19)
#define DT_CUSTOM_RANGE
// DipStick 2.0 on the Rev.D and the V3: the PORT 2 screens and the resonance marks (as
// dt_screens.h, which comes later; the declarations below need them now)
#if defined(DT_FV2) && !defined(DT_FV2_REVC) && !defined(DT_F1)
#define DT_S21
#define DT_RES_MARK
#endif
#define DT_BAND_CUSTOM    DT_BAND_COUNT
#define DT_BANDS_ALL      (DT_BAND_COUNT + 1)
#define DT_BAND_HF_FIRST    0
#define DT_BAND_VU_FIRST   10
#define DT_BAND_LORA_FIRST 16
#define DT_BAND_SVC_FIRST  19
enum { DT_MODE_BAND = 0, DT_MODE_CW, DT_MODE_DIGI, DT_MODE_SSB, DT_MODE_AM, DT_MODE_FM, DT_MODE_COUNT };
enum { DT_ITU_R1 = 1, DT_ITU_R2 = 2, DT_ITU_R3 = 3 };
typedef struct { uint8_t flags, stamp; float swr, r, x; freq_t f_dip, bw_lo, bw_hi; } dt_result_t;
extern const dt_band_t dt_bands[DT_BANDS_ALL];
extern freq_t dt_custom_lo, dt_custom_hi;        // the custom range's edges in Hz; hi 0 = none set
extern int8_t dt_mode;
extern int8_t dt_itu;
freq_t dt_band_lo(int b);
freq_t dt_band_hi(int b);
freq_t dt_band_center(int b);
void dt_mode_apply(void);
void dt_itu_apply(int region);
#ifdef DT_RES_MARK                               // as nanovna.h
typedef struct { freq_t f; float r, swr; } dt_reson_t;
#define DT_X_DEAD 2.0f
int dt_resonances(dt_reson_t *out, int max, int8_t *side, float dead);
#endif
#ifdef DT_S21                                    // PORT 2 (S21), as nanovna.h
float dt_s21_db(int i);
float dt_s21_db_at(freq_t f);
void  dt_s21_window(int b, int wide, freq_t *lo, freq_t *hi);
int   dt_s21_slot(freq_t lo, freq_t hi, freq_t wlo, freq_t whi, int need_thru);
enum { DT_FILT_NOSIG = 1, DT_FILT_FLAT, DT_FILT_BAND, DT_FILT_LOW, DT_FILT_HIGH, DT_FILT_NOTCH };
typedef struct { uint8_t type; float peak_db, notch_db; freq_t f_peak, f_notch, f_lo, f_hi; } dt_filter_t;
void  dt_filter_analyze(dt_filter_t *r, float ref);
#endif
typedef struct { uint8_t flags; float delay; float loss_lo, loss_hi; freq_t f_lo, f_hi; } dt_cable_t;
#define DT_CABLE_VALID   0x01
#define DT_CABLE_SHORT   0x02
#define DT_CABLE_LOADED  0x04
#define DT_CABLE_ALIAS   0x08
#define DT_CFG_FLAGS_RAW  config._reserved[1]
#define DT_FLAG_Z75       0x10
#define DT_CAL_IMPORTED 0xD1
#define DT_CAL_FROM_SD  0xD2
#define DT_CAL_STARTER  0xD3
float dt_port_z(void);

//------------------------------------------------------------------------------
// What is kept in flash (addresses in hw.h, clear of the stock firmware's own data)
//------------------------------------------------------------------------------
#define FV2_MAGIC      0x44543246u                  // "F2TD"
#define CONFIG_ADDR    (FLASH2_BASE)                // 1 sector
#define RESULTS_ADDR   (FLASH2_BASE + 0x0800u)      // 1 sector: saved results
#define SLOT_ADDR(i)   (FLASH2_BASE + 0x1000u + (uint32_t)(i) * 0x2000u)   // 4 sectors a calibration
#define DT_RESULTS_SIZE 0x800

typedef struct {
  uint32_t magic;
  freq_t _cal_frequency0, _cal_frequency1, _frequency0, _frequency1;
  uint16_t _cal_status, _sweep_points, _cal_sweep_points;
  uint8_t _reserved, _spare;
  float _cal_data[5][SWEEP_POINTS_MAX][2];
  uint32_t checksum;
} properties_t;
_Static_assert(sizeof(properties_t) <= 0x2000, "a calibration fits its four sectors");

typedef struct {
  uint32_t magic;
  uint8_t _reserved[4];                             // DipStick's own settings (theme, flags, band)
  uint8_t _brightness, _band_mode;
  uint8_t touch_ok, _spare;
  int32_t touch[5];                                 // axes swapped, then x and y: reading at the first target, change to the next
  uint32_t checksum;
} config_t;

static properties_t current_props;
static config_t config = {FV2_MAGIC, {0}, 70, 0, 0, 0, {0}, 0};
#define frequency0       current_props._frequency0
#define frequency1       current_props._frequency1
#define sweep_points     current_props._sweep_points
#define cal_frequency0   current_props._cal_frequency0
#define cal_frequency1   current_props._cal_frequency1
#define cal_sweep_points current_props._cal_sweep_points
#define cal_status       current_props._cal_status
#define cal_data         current_props._cal_data

static float measured[2][SWEEP_POINTS_MAX][2];
// As main.c: true from a completed sweep until what is swept changes, so the DT screens
// (dt_ui_draw) never analyse the previous range's data as the new one's.
// set_sweep_frequency() and load_properties() always clear it, set_sweep_points() when the count changes.
static bool dt_sweep_fresh;
static struct { bool enabled; int type; } trace[TRACES_MAX];
static int ui_mode = UI_NORMAL;
static uint16_t operation_requested, redraw_request, last_button;
static systime_t last_button_down_ticks;
static uint16_t spi_buffer[SPI_BUFFER_SIZE];

static uint32_t checksum(const void *p, uint32_t len) {
  const uint32_t *w = (const uint32_t *)p;
  uint32_t v = 0;
  for (uint32_t i = 0; i < len / 4; i++) v = ((v << 5) | (v >> 27)) + w[i];
  return v;
}

static int config_save(void) {
  config.magic = FV2_MAGIC;
  config.checksum = checksum(&config, offsetof(config_t, checksum));
  return flash2_erase(CONFIG_ADDR, FLASH2_SECTOR) && flash2_write(CONFIG_ADDR, &config, sizeof config) ? 0 : -1;
}
static void config_load(void) {
  const config_t *c = (const config_t *)CONFIG_ADDR;
  if (c->magic == FV2_MAGIC && c->checksum == checksum(c, offsetof(config_t, checksum))) config = *c;
}

static const properties_t *get_properties(int id) {
  if (id < 0 || id >= SAVEAREA_MAX) return NULL;
  const properties_t *p = (const properties_t *)SLOT_ADDR(id);
  if (p->magic != FV2_MAGIC || p->checksum != checksum(p, offsetof(properties_t, checksum))) return NULL;
  return p;
}
static bool caldata_verify(int id) { return get_properties(id) != NULL; }
static int caldata_save(int id) {
  if (id < 0 || id >= SAVEAREA_MAX) return -1;
  current_props.magic = FV2_MAGIC;
  current_props.checksum = checksum(&current_props, offsetof(properties_t, checksum));
  return flash2_erase(SLOT_ADDR(id), 0x2000) && flash2_write(SLOT_ADDR(id), &current_props, sizeof current_props) ? 0 : -1;
}
static void caldata_clear(int id) {                 // CLEAR in Calibrate, and a whole range replacing what is inside it
  if (id >= 0 && id < SAVEAREA_MAX) flash2_erase(SLOT_ADDR(id), 0x2000);
}
static int load_properties(int id) {
  const properties_t *p = get_properties(id);
  if (!p) return -1;
  current_props = *p;
  dt_sweep_fresh = false;
  return 0;
}
static int dt_import_old_cal(void) { return 0; }    // nothing from another firmware to bring in

static void dt_results_write(const void *buf) {
  if (flash2_erase(RESULTS_ADDR, FLASH2_SECTOR)) flash2_write(RESULTS_ADDR, buf, DT_RESULTS_SIZE);
}
#define DT_SAVED_AREA ((const dt_saved_t *)RESULTS_ADDR)
#define DT_SAVED_WRITE(buf) dt_results_write(buf)

//------------------------------------------------------------------------------
// Time
//------------------------------------------------------------------------------
static systime_t chVTGetSystemTimeX(void) { return now_ms(); }
// The USB console (usb.c, shell.c; slagathor34's Rev.D work, on Rev.C too): served from every wait
// and between the points of a sweep, because nothing here runs from an interrupt but the port's own.
// Elsewhere it is nothing.
#ifdef DT_FV2_USB
static void shell_poll(void);
static int shell_line_waiting(void);
static void console_poll(void) { usb_poll(); shell_poll(); }
#else
static void console_poll(void) {}
static int shell_line_waiting(void) { return 0; }
#endif
static void chThdSleepMilliseconds(int ms) {
  uint32_t t = now_ms();
  // the turn count is a backstop (about twice as long), so a stopped timer could never hang the unit
  for (uint32_t turns = (uint32_t)ms * 500u + 500u; turns && now_ms() - t < (uint32_t)ms; turns--) { spin(200); console_poll(); }
}

//------------------------------------------------------------------------------
// Sweep and calibration
//------------------------------------------------------------------------------
#ifdef DT_F1                                // original NanoVNA-F: codec frames at 48 kHz, whole milliseconds
#define NSAMP_SWEEP 96u                     // 2 ms a reading
#define NSAMP_CAL   384u                    // 8 ms a reading while calibrating
#else                                       // the F V2 receiver: see RF_ADC_HZ in rf.h
#define NSAMP_SWEEP RF_NSAMP_SWEEP          // 0.6 ms a reading
#define NSAMP_CAL   RF_NSAMP_CAL            // 2 ms a reading while calibrating
#endif
static uint32_t sweep_nsamp = NSAMP_SWEEP;
static void input_poll(void);
static bool safe_start;                     // left key held at power-on (see main)
#if !defined(DT_FV3) && !defined(DT_F1)
static void dt_apply_rotation(void);
#endif

static freq_t getFrequency(int i) {
  int n = sweep_points > 1 ? sweep_points - 1 : 1;
  return frequency0 + (freq_t)((uint64_t)(frequency1 - frequency0) * (uint32_t)i / (uint32_t)n);
}
static freq_t getFrequencyStep(void) { return sweep_points > 1 ? (frequency1 - frequency0) / (sweep_points - 1) : 0; }
static freq_t get_sweep_frequency(int t) {
  return t == ST_CENTER ? frequency0 / 2 + frequency1 / 2 : t == ST_START ? frequency0 : t == ST_SPAN ? frequency1 - frequency0 : frequency1;
}
static void set_sweep_points(int n) {
  if (n < SWEEP_POINTS_MIN) n = SWEEP_POINTS_MIN;
  if (n > SWEEP_POINTS_MAX) n = SWEEP_POINTS_MAX;
  if (n != sweep_points) dt_sweep_fresh = false;
  sweep_points = (uint16_t)n;
}
static void set_sweep_frequency(int t, freq_t f) {
  if (f < FREQUENCY_MIN) f = FREQUENCY_MIN;
  if (f > FREQUENCY_MAX) f = FREQUENCY_MAX;
  dt_sweep_fresh = false;
  if (t == ST_CW) { frequency0 = frequency1 = f; return; }
  if (t == ST_START) { frequency0 = f; if (frequency1 < f) frequency1 = f; }
  else { frequency1 = f; if (frequency0 > f) frequency0 = f; }
}

// S11m' = S11m - Ed;  S11a = S11m' / (Er + Es S11m')
static void apply_error_term(float d[2], float c[3][2]) {
  float mr = d[0] - c[ETERM_ED][0], mi = d[1] - c[ETERM_ED][1];
  float er = c[ETERM_ER][0] + mr * c[ETERM_ES][0] - mi * c[ETERM_ES][1];
  float ei = c[ETERM_ER][1] + mr * c[ETERM_ES][1] + mi * c[ETERM_ES][0];
  float sq = er * er + ei * ei;
  if (sq <= 0) return;
  d[0] = (mr * er + mi * ei) / sq;
  d[1] = (mi * er - mr * ei) / sq;
}
#if defined(DT_FV2) && !defined(DT_FV2_REVC) && !defined(DT_FV3) && !defined(DT_F1)
// Rev.D with screen 00 80 00 (issue #192): two owners see what Rev.C boards showed before their
// fix (#116), Cable Check reading 0.00 m while it still tells an open end from a short. The Rev.D
// this file was written on has screen 00 40 00 and reads correctly, so the phase is turned back
// for screen 00 80 00 only, set at start-up. A test: confirmed when an open jumper reads -j.
static bool revd_mirror;
#endif
// A calibrated S11 from a measured one, for the screen's sweep and for the USB console's scan alike
static void apply_cal(float d[2], float c[3][2]) {
  apply_error_term(d, c);
#if defined(DT_FV2_REVC) && !defined(DT_F1)
  // Rev.C: the raw reading comes out with its phase mirrored (issue #116: an open stub read
  // inductive, the Smith trace turned the wrong way, Cable Check read 0.00 m). The three
  // calibration parts are all on the real axis, so a calibration taken from mirrored readings
  // gives the mirror image of the true reflection: turn it back here. Raw and saved calibration
  // data are left as they are, so calibrations taken with earlier builds stay good.
  d[1] = -d[1];
#elif defined(DT_FV3)
  // NanoVNA-F V3: mirrored too (issue #53: inductive and capacitive read swapped against a
  // NanoVNA-H on the same antenna). The first mixer's signal is always above the test signal, so
  // the mirror is the same at all frequencies. Calibrations taken with V0.2 stay good.
  d[1] = -d[1];
#elif defined(DT_FV2) && !defined(DT_F1)
  if (revd_mirror) d[1] = -d[1];          // Rev.D with screen 00 80 00: as Rev.C above (#192)
#endif
}
#if !defined(DT_FV3) && !defined(DT_F1)    // the F V3's own source switch-over is left for an F V3 owner to confirm
#define CAL_SPLIT_HZ RF_LF_LIMIT
#endif
// Error terms at f, from the stored calibration's own frequency grid
static void cal_interpolate(freq_t f, float c[3][2]) {
  int n = cal_sweep_points, i = 0;
  float t = 0;
  if (n < 2 || f <= cal_frequency0) i = 0;
  else if (f >= cal_frequency1) { i = n - 2; t = 1; }
  else {
    uint32_t span = cal_frequency1 - cal_frequency0;
    uint64_t pos = (uint64_t)(f - cal_frequency0) * (uint32_t)(n - 1);
    i = (int)(pos / span);
    t = (float)(uint32_t)(pos % span) / (float)span;
    if (i > n - 2) { i = n - 2; t = 1; }
#ifdef CAL_SPLIT_HZ
    freq_t fa = cal_frequency0 + (freq_t)((uint64_t)span * (uint32_t)i / (uint32_t)(n - 1));
    freq_t fb = cal_frequency0 + (freq_t)((uint64_t)span * (uint32_t)(i + 1) / (uint32_t)(n - 1));
    if (fa < CAL_SPLIT_HZ && fb >= CAL_SPLIT_HZ) t = f < CAL_SPLIT_HZ ? 0.0f : 1.0f;
#endif
  }
  for (int k = 0; k < 3; k++)
    for (int j = 0; j < 2; j++) {
      float a = cal_data[k][i][j], b = n > 1 ? cal_data[k][i + 1][j] : a;
      c[k][j] = a + (b - a) * t;
    }
}

#ifdef DT_S21
// The same place in the calibration's grid, for one term: the transmission term below
static int cal_pos(freq_t f, float *tp) {
  int n = cal_sweep_points, i = 0;
  float t = 0;
  if (n < 2 || f <= cal_frequency0) i = 0;
  else if (f >= cal_frequency1) { i = n - 2; t = 1; }
  else {
    uint32_t span = cal_frequency1 - cal_frequency0;
    uint64_t pos = (uint64_t)(f - cal_frequency0) * (uint32_t)(n - 1);
    i = (int)(pos / span);
    t = (float)(uint32_t)(pos % span) / (float)span;
    if (i > n - 2) { i = n - 2; t = 1; }
#ifdef CAL_SPLIT_HZ
    freq_t fa = cal_frequency0 + (freq_t)((uint64_t)span * (uint32_t)i / (uint32_t)(n - 1));
    freq_t fb = cal_frequency0 + (freq_t)((uint64_t)span * (uint32_t)(i + 1) / (uint32_t)(n - 1));
    if (fa < CAL_SPLIT_HZ && fb >= CAL_SPLIT_HZ) t = f < CAL_SPLIT_HZ ? 0.0f : 1.0f;
#endif
  }
  *tp = t;
  return i;
}
static void cal_term(int k, int i, float t, float out[2]) {
  for (int j = 0; j < 2; j++) {
    float a = cal_data[k][i][j], b = cal_sweep_points > 1 ? cal_data[k][i + 1][j] : a;
    out[j] = a + (b - a) * t;
  }
}
#endif

#ifdef DT_S21
// PORT 2. A sweep reads it only while something uses it (a PORT 2 screen, or the THRU step), so
// Antenna Check and the rest sweep exactly as before. With a calibration that has the THRU step
// the reading is multiplied by Et, which is 1 / (the bare cable's reading).
static bool sweep_s21_raw;                  // cal_collect(CAL_THRU): PORT 2 as the receiver reads it
static bool sweep_wants_s21(void);          // a PORT 2 screen is open (below, after dt_ui.c)
#endif

// One sweep into measured[0]. Returns false if a key or touch cut it short.
static bool sweep(bool break_on_operation) {
  int n = sweep_points;
  bool apply = (cal_status & CALSTAT_APPLY) != 0;
  bool same_grid = cal_frequency0 == frequency0 && cal_frequency1 == frequency1 && cal_sweep_points == n;
#ifdef DT_S21
  bool s21 = sweep_s21_raw || sweep_wants_s21();
  bool et = apply && (cal_status & CALSTAT_ET) && !sweep_s21_raw;
#endif
  for (int i = 0; i < n; i++) {
    freq_t f = getFrequency(i);
    cf_t g;
    rf_set_freq(f);
#ifdef DT_S21
    if (s21) {
      cf_t th;
      rf_measure_s11_s21(&g, &th, sweep_nsamp);
      if (et) {
        float e[2], t = 0;
        int k = same_grid ? i : cal_pos(f, &t);
        if (same_grid) { e[0] = cal_data[ETERM_ET][i][0]; e[1] = cal_data[ETERM_ET][i][1]; }
        else cal_term(ETERM_ET, k, t, e);
        float re = th.re * e[0] - th.im * e[1];
        th.im = th.re * e[1] + th.im * e[0]; th.re = re;
#ifdef DT_FV3
        th.im = -th.im;                     // the V3 reads phase mirrored (apply_cal): the calibrated S21 is turned back too
#endif
      }
      measured[1][i][0] = th.re; measured[1][i][1] = th.im;
    } else
#endif
    rf_measure_s11(&g, sweep_nsamp);
    float d[2] = {g.re, g.im};
    if (apply) {
      float c[3][2];
      if (same_grid) memcpy(c, (float[3][2]){{cal_data[0][i][0], cal_data[0][i][1]}, {cal_data[1][i][0], cal_data[1][i][1]},
                                             {cal_data[2][i][0], cal_data[2][i][1]}}, sizeof c);
      else cal_interpolate(f, c);
      apply_cal(d, c);
    }
    measured[0][i][0] = d[0]; measured[0][i][1] = d[1];
    if ((i & 15) == 0) (void)now_ms();
    console_poll();                         // between two readings, never during one
    if (break_on_operation) {
      input_poll();
      if (operation_requested || shell_line_waiting()) return false;   // a console command waits no longer than a key
    }
  }
  return true;
}
static void dt_sweep_now(freq_t lo, freq_t hi, uint16_t points) {
  set_sweep_points(points);
  set_sweep_frequency(ST_START, lo);
  set_sweep_frequency(ST_STOP, hi);
  sweep(false);
}

static void eterm_set(int term, float re, float im) {
  for (int i = 0; i < sweep_points; i++) { cal_data[term][i][0] = re; cal_data[term][i][1] = im; }
}
// Es = (S11mo' + S11ms') / (S11mo' - S11ms'), with S11m' = S11m - Ed
static void eterm_calc_es(void) {
  for (int i = 0; i < sweep_points; i++) {
    float or_ = cal_data[CAL_OPEN][i][0] - cal_data[ETERM_ED][i][0], oi = cal_data[CAL_OPEN][i][1] - cal_data[ETERM_ED][i][1];
    float sr = cal_data[CAL_SHORT][i][0] - cal_data[ETERM_ED][i][0], si = cal_data[CAL_SHORT][i][1] - cal_data[ETERM_ED][i][1];
    float nr = sr + or_, ni = si + oi, dr = or_ - sr, di = oi - si, d = dr * dr + di * di;
    if (d <= 0) d = 1e-12f;
    cal_data[ETERM_ES][i][0] = (nr * dr + ni * di) / d;
    cal_data[ETERM_ES][i][1] = (ni * dr - nr * di) / d;
  }
  cal_status &= ~CALSTAT_OPEN;
  cal_status |= CALSTAT_ES;
}
// Er = sign * (1 - sign * Es) * S11ms'
static void eterm_calc_er(int sign) {
  for (int i = 0; i < sweep_points; i++) {
    float sr = cal_data[CAL_SHORT][i][0] - cal_data[ETERM_ED][i][0], si = cal_data[CAL_SHORT][i][1] - cal_data[ETERM_ED][i][1];
    float esr = cal_data[ETERM_ES][i][0], esi = cal_data[ETERM_ES][i][1];
    if (sign > 0) { esr = -esr; esi = -esi; }
    esr = 1 + esr;
    float err = esr * sr - esi * si, eri = esr * si + esi * sr;
    if (sign < 0) { err = -err; eri = -eri; }
    cal_data[ETERM_ER][i][0] = err;
    cal_data[ETERM_ER][i][1] = eri;
  }
  cal_status &= ~CALSTAT_SHORT;
  cal_status |= CALSTAT_ER;
}
static void cal_collect(int type) {
  static const struct { uint16_t set, clr; } how[] = {
    [CAL_LOAD]  = {CALSTAT_LOAD,  (uint16_t)~(CALSTAT_APPLY)},
    [CAL_OPEN]  = {CALSTAT_OPEN,  (uint16_t)~(CALSTAT_ES | CALSTAT_ER | CALSTAT_APPLY)},
    [CAL_SHORT] = {CALSTAT_SHORT, (uint16_t)~(CALSTAT_ES | CALSTAT_ER | CALSTAT_APPLY)},
  };
#ifdef DT_S21
  // The THRU step is added to a calibration that is complete, on that calibration's own points
  // (dt_thru_arm() puts the sweep there). No isolation step: Ex is taken as zero.
  if (type == CAL_THRU) {
    if (cal_frequency0 != frequency0 || cal_frequency1 != frequency1 || cal_sweep_points != sweep_points) return;
    cal_status &= (uint16_t)~CALSTAT_ET;
    cal_status |= CALSTAT_THRU;
    sweep_nsamp = NSAMP_CAL; sweep_s21_raw = true;
    sweep(false);
    sweep_s21_raw = false; sweep_nsamp = NSAMP_SWEEP;
    memcpy(cal_data[CAL_THRU], measured[1], sizeof measured[1]);
    return;
  }
#endif
  if (type < 0 || type > CAL_SHORT) return;            // no ISOLATION here
  if (cal_frequency0 != frequency0 || cal_frequency1 != frequency1 || cal_sweep_points != sweep_points) {
    cal_status = 0;
    cal_frequency0 = frequency0; cal_frequency1 = frequency1; cal_sweep_points = sweep_points;
  }
  cal_status &= how[type].clr;
  cal_status |= how[type].set;
  sweep_nsamp = NSAMP_CAL;
  sweep(false);                                        // APPLY is off: raw readings
  sweep_nsamp = NSAMP_SWEEP;
  memcpy(cal_data[type], measured[0], sizeof measured[0]);
}
static void cal_done(void) {
  if (!(cal_status & CALSTAT_LOAD)) eterm_set(ETERM_ED, 0, 0);
  if ((cal_status & CALSTAT_SHORT) && (cal_status & CALSTAT_OPEN)) { eterm_calc_es(); eterm_calc_er(-1); }
  else if (cal_status & CALSTAT_OPEN) {
    memcpy(cal_data[CAL_SHORT], cal_data[CAL_OPEN], sizeof cal_data[0]);
    cal_status &= ~CALSTAT_OPEN;
    eterm_set(ETERM_ES, 0, 0); eterm_calc_er(1);
  } else if (cal_status & CALSTAT_SHORT) { eterm_set(ETERM_ES, 0, 0); eterm_calc_er(-1); }
#ifdef DT_S21
  if (cal_status & CALSTAT_THRU) {                     // Et = 1 / S21 of the bare cable, kept inverted as in NanoVNA-D
    for (int i = 0; i < sweep_points; i++) {
      float r = cal_data[CAL_THRU][i][0], im = cal_data[CAL_THRU][i][1], sq = r * r + im * im;
      if (sq <= 0) sq = 1e-12f;
      cal_data[ETERM_ET][i][0] = r / sq;
      cal_data[ETERM_ET][i][1] = -im / sq;
    }
    cal_status &= (uint16_t)~CALSTAT_THRU;
    cal_status |= CALSTAT_ET;
  }
#endif
  cal_status |= CALSTAT_APPLY;
}

// Readouts the analyzer asks the firmware for
static float linear(const float *v) { return sqrtf(v[0] * v[0] + v[1] * v[1]); }
static inline void vna_sincosf(float a, float *sn, float *cs) { a *= 2 * VNA_PI; *sn = sinf(a); *cs = cosf(a); }
static void dt_rereference(const float *v, float *o);   // in dt_analyzer.c
static float swr(int i, const float *v) {
  (void)i;
  float g[2]; dt_rereference(v, g);
  float x = linear(g);
  return x > 0.99f ? INFINITY : (1 + x) / (1 - x);
}
// Z = 50 (1 + G) / (1 - G)
static void z_of(const float *v, float *r, float *x) {
  float dr = 1 - v[0], di = -v[1], d = dr * dr + di * di;
  if (d < 1e-12f) d = 1e-12f;
  *r = 50 * ((1 + v[0]) * dr + v[1] * di) / d;
  *x = 50 * (v[1] * dr - (1 + v[0]) * di) / d;
}
static float resistance(int i, const float *v) { (void)i; float r, x; z_of(v, &r, &x); return r; }
static float reactance(int i, const float *v)  { (void)i; float r, x; z_of(v, &r, &x); return x; }

// Parts of NanoVNA-D that have nothing to do here
static void set_trace_type(int t, int ty, int ch) { (void)ch; trace[t].type = ty; }
static void set_trace_enable(int t, bool e) { trace[t].enabled = e; }
static void plot_set_measure_mode(int m) { (void)m; }
static void request_to_redraw(int f) { redraw_request |= (uint16_t)f; }
static void si5351_set_band_mode(uint16_t t) { (void)t; }
#if !defined(DT_FV3) && !defined(DT_F1)
static void lcd_set_rotation(uint8_t r) { lcd_set_orient(r == 1); }
static void lcd_set_flip(bool f) { (void)f; }
static void lcd_setBrightness(int b) { lcd_brightness(b); }
#else
static void lcd_set_rotation(uint8_t r) { (void)r; }
static void lcd_set_flip(bool f) { (void)f; }
static void lcd_setBrightness(int b) { (void)b; }        // backlight is simply on for now
#endif
static void ui_mode_normal(void) { ui_mode = UI_NORMAL; }

//------------------------------------------------------------------------------
// Battery, screen
//------------------------------------------------------------------------------
static int adc_vbat_read(void) {
  static uint32_t next; static int mv;
  uint32_t t = now_ms();
  if (!mv || (int32_t)(t - next) >= 0) {
    int pin = bat_pin_mv();
#ifdef DT_F1
    // Two dividers are in use. Hardware 2.2 puts half the battery on PC0 (1.5 to 2.1 V for a cell at
    // 3.0 to 4.2 V). Hardware 3.1 and 3.2 put about one eleventh on it: owners' probe readings were
    // 0.36 to 0.38 V on cells the stock firmware showed near 4.1 V (issue #52), which is why the gauge
    // read 0%. The two ranges cannot overlap, so the reading itself says which board this is. The
    // 11.3 is from those readings. On 3.2 it is 11.1, the factor the stock firmware 1.0.5 uses there
    // (found by inksmudge16, issue #52).
    int now_mv = pin < 800 ? pin * (hw_f1_is_32() ? 111 : 113) / 10 : pin * 2;
    // Owners saw the level wander by a few percent as screens changed (the cell sags a little under
    // load, and one eleventh of that is near the converter's step). Average over about 16 seconds.
    mv = mv ? (mv * 7 + now_mv + 4) / 8 : now_mv;
#else
    mv = pin * 2;                                    // PC0 sees half the battery
#endif
    next = t + 2000;
  }
  return mv;
}

// The layout is 480 x 798 real pixels on a 480 x 800 panel: centred, the edge colours carried into the one-line margins
#define UI_Y0 ((LCD_H - DT_DH) / 2)
static uint16_t unswap(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static void lcd_bulk(int x, int y, int w, int h) {
  if (y == 0) fill(0, 0, LCD_W, UI_Y0, unswap(spi_buffer[w - 1]));      // top right: the status bar's own colour
  lcd_blit_swapped(x, UI_Y0 + y, w, h, spi_buffer);
  if (y + h >= DT_DH) fill(0, UI_Y0 + DT_DH, LCD_W, LCD_H - UI_Y0 - DT_DH, unswap(spi_buffer[w * h - 1]));
}

//------------------------------------------------------------------------------
// Keys. Left, middle and right become the jog's up, push and down.
//------------------------------------------------------------------------------
#define KEY_DEBOUNCE_MS 20
#define KEY_LONG_MS     500
static int get_buttons(void) {
  int b = buttons();
  return (b & BTN_LEFT ? BUTTON_DOWN : 0) | (b & BTN_RIGHT ? BUTTON_UP : 0) | (b & BTN_MID ? BUTTON_PUSH : 0);
}
// A fresh press of each key since the last call
static uint16_t btn_check(void) {
  uint32_t now = now_ms();
  if (now - last_button_down_ticks < KEY_DEBOUNCE_MS) return 0;
  int cur = get_buttons(), down = cur & ~last_button;
  uint16_t st = 0;
  if (cur != last_button) last_button_down_ticks = now;
  last_button = (uint16_t)cur;
  if (down & BUTTON_PUSH) st |= EVT_BUTTON_SINGLE_CLICK;
  if (down & BUTTON_UP) st |= EVT_UP;
  if (down & BUTTON_DOWN) st |= EVT_DOWN;
  return st;
}
// After a push: a click when it is let go, or "long" once it has been held half a second
static uint16_t btn_wait_release(void) {
  uint32_t t0 = now_ms();
  for (;;) {
    chThdSleepMilliseconds(5);
    if (!(get_buttons() & BUTTON_PUSH)) { last_button &= (uint16_t)~BUTTON_PUSH; last_button_down_ticks = now_ms(); return EVT_BUTTON_SINGLE_CLICK; }
    if (now_ms() - t0 >= KEY_LONG_MS) return EVT_BUTTON_DOWN_LONG;
  }
}

//------------------------------------------------------------------------------
// Touch
//------------------------------------------------------------------------------
#define TC_X0 60                            // calibration targets, real pixels
#define TC_X1 420
#define TC_Y0 150
#define TC_Y1 650
static int touch_down, touch_px, touch_py;  // last position, real pixels

static int touch_sample(void) {
  int rx, ry;
  if (!config.touch_ok || !touch_raw(&rx, &ry)) return 0;
  int a = config.touch[0] ? ry : rx, b = config.touch[0] ? rx : ry;
  touch_px = TC_X0 + (a - config.touch[1]) * (TC_X1 - TC_X0) / config.touch[2];
  touch_py = TC_Y0 + (b - config.touch[3]) * (TC_Y1 - TC_Y0) / config.touch[4];
  return 1;
}
static bool dt_console_waiting(void) { return shell_line_waiting() != 0; }   // a command typed on the USB console
static int touch_check(void) {
  int now = touch_sample();
  if (now && !touch_down) {                 // two readings that agree, so a glitch is not a tap
    int x = touch_px, y = touch_py;
    chThdSleepMilliseconds(3);
    if (!touch_sample() || abs(touch_px - x) > 24 || abs(touch_py - y) > 24) return EVT_TOUCH_NONE;
    touch_down = 1;
    return EVT_TOUCH_PRESSED;
  }
  if (!now && touch_down) { touch_down = 0; return EVT_TOUCH_RELEASED; }
  return now ? EVT_TOUCH_DOWN : EVT_TOUCH_NONE;
}
// DipStick wants the position on the H4's landscape grid and turns it upright itself
static void touch_position(int *x, int *y) {
  int px = touch_px * 2 / DT_SCALE2, py = (touch_py - UI_Y0) * 2 / DT_SCALE2;   // layout pixels, portrait
  if (px < 0) px = 0;
  if (px > 319) px = 319;
  if (py < 0) py = 0;
  if (py > DT_H - 1) py = DT_H - 1;
  *x = py;
  *y = LCD_HEIGHT - 1 - px;
}

static void cross(int x, int y, uint16_t c) { fill(x - 24, y - 2, 49, 5, c); fill(x - 2, y - 24, 5, 49, c); }
// Three targets: top left, top right, bottom left. Any key skips (touch stays off until it is done).
static void ui_touch_cal_exec(void) {
  static const int16_t tx[3] = {TC_X0, TC_X1, TC_X0}, ty[3] = {TC_Y0, TC_Y0, TC_Y1};
  int raw[3][2];
#if !defined(DT_FV3) && !defined(DT_F1)
  lcd_set_orient(0);
#endif
  fill(0, 0, LCD_W, LCD_H, C_BG);
  text(LCD_W / 2, 300, &dt_font_big, C_ACCENT, C_BG, 1, CN("Touch calibration", "触摸校准"));
  text(LCD_W / 2, 350, &dt_font_body, C_TEXT, C_BG, 1, CN("Touch the centre of each yellow cross", "触摸每个黄色十字的中心"));
  text(LCD_W / 2, 380, &dt_font_body, C_TEXT, C_BG, 1, CN("with a fingernail or stylus.", "请用指甲或触控笔。"));
  text(LCD_W / 2, 430, &dt_font_body, C_MUTED, C_BG, 1, CN("Any key: skip (keys still work everything)", "按任意键跳过（按键仍可操作所有功能）"));
  while (buttons()) chThdSleepMilliseconds(10);
  {
    // Opened by a tap on its Settings row: wait for that finger to lift, or the
    // first cross is taken from where the row was (a key still skips)
    int rx, ry;
    while (touch_raw(&rx, &ry) && !buttons()) chThdSleepMilliseconds(10);
    chThdSleepMilliseconds(150);
  }
  for (int s = 0; s < 3; s++) {
    cross(tx[s], ty[s], C_ACCENT);
    int held = 0, x = 0, y = 0, sx = 0, sy = 0;
    while (held < 8) {
      if (buttons()) { while (buttons()) chThdSleepMilliseconds(10); goto out; }
      int rx, ry;
      if (touch_raw(&rx, &ry)) {
        if (held && (abs(rx - x) > 120 || abs(ry - y) > 120)) { held = 0; sx = sy = 0; }
        x = rx; y = ry; sx += rx; sy += ry; held++;
      } else { held = 0; sx = sy = 0; }
      chThdSleepMilliseconds(8);
    }
    raw[s][0] = sx / 8; raw[s][1] = sy / 8;
    cross(tx[s], ty[s], C_GOOD);
    int rx, ry;
    while (touch_raw(&rx, &ry)) chThdSleepMilliseconds(10);
    chThdSleepMilliseconds(150);
  }
  {
    // which raw axis moved between the two top targets?
    int swap = abs(raw[1][0] - raw[0][0]) < abs(raw[1][1] - raw[0][1]);
    int ux = swap ? 1 : 0, uy = swap ? 0 : 1;
    int bx = raw[1][ux] - raw[0][ux], by = raw[2][uy] - raw[0][uy];
    if (abs(bx) > 400 && abs(by) > 400) {
      config.touch[0] = swap; config.touch[1] = raw[0][ux]; config.touch[2] = bx;
      config.touch[3] = raw[0][uy]; config.touch[4] = by;
      config.touch_ok = 1;
      config_save();
    } else {
      fill(0, 500, LCD_W, 80, C_BG);
      text(LCD_W / 2, 520, &dt_font_body, C_BAD, C_BG, 1, CN("Touch calibration failed - try again", "触摸校准失败，请重试"));
      chThdSleepMilliseconds(1200);
    }
  }
out:
#if !defined(DT_FV3) && !defined(DT_F1)
  dt_apply_rotation();
#endif
  last_button = (uint16_t)get_buttons();
  last_button_down_ticks = now_ms();
  request_to_redraw(REDRAW_ALL);
}

static void input_poll(void) {
  int rx, ry;
  if (get_buttons() != last_button) operation_requested |= OP_LEVER;
  if (config.touch_ok && touch_raw(&rx, &ry)) operation_requested |= OP_TOUCH;
}

//------------------------------------------------------------------------------
// The DipStick modules themselves
//------------------------------------------------------------------------------
bool dt_ui_active(void);
bool dt_ui_draw(uint16_t redraw);
void dt_ui_start(void);
void dt_ui_enter(void);
// Tune Mode on a frequency that no calibration covers measures uncalibrated, and does not leave the
// calibration of another range applied (from romeo-echo-mike's #165; on the H4 in DT-2.0)
#define DT_TUNE_UNCAL
#include "../vna_modules/dt_analyzer.c"
#include "../vna_modules/dt_ui.c"
#ifdef DT_S21
// Loss / Gain (the live chart), Filter Check and Choke Check with its JIG steps
static bool sweep_wants_s21(void) {
  return U.view == V_FILTER || U.view == V_CHOKE || (U.view == V_CHART && U.chart == DT_CHART_LOSS);
}
#endif
#include "callsign.c"

#ifdef DT_FV2_USB
//------------------------------------------------------------------------------
// The USB console: what shell.c asks of its includer (slagathor34's Rev.D work; this port
// measures S11 only, so S21 is zeros and the S21 gain and raw probe are not there)
//------------------------------------------------------------------------------
static void sh_out(const char *s, unsigned n) { usb_write(s, n); }
static int  sh_in(void) { return usb_read(); }
// One point for "scan", corrected with the calibration in use when it covers the frequency
static int sh_measure(uint32_t hz, int mask, float s11[2], float s21[2]) {
  cf_t g;
  int ok = 1;
  rf_set_freq(hz);
  if (mask & 2) {
    ok = rf_measure_s11(&g, sweep_nsamp);
    s11[0] = g.re; s11[1] = g.im;
    if ((cal_status & CALSTAT_APPLY) && hz >= cal_frequency0 && hz <= cal_frequency1) {
      float c[3][2];
      cal_interpolate(hz, c);
      apply_cal(s11, c);
    }
  }
  if (mask & 4) { s21[0] = 0; s21[1] = 0; }
  return ok;
}
static int  sh_ui_points(void) { return sweep_points; }
static uint32_t sh_ui_freq(int i) { return getFrequency(i); }
static void sh_ui_data(int ch, int i, float v[2]) { v[0] = measured[ch][i][0]; v[1] = measured[ch][i][1]; }
static int  sh_vbat_mv(void) { return bat_pin_mv() * 2; }   // PC0 sees half the battery
static void sh_gain(int g) { (void)g; }
static int sh_raw(uint32_t hz, int db10[3], int lo[3], int hi[3]) { (void)hz; (void)db10; (void)lo; (void)hi; return 0; }
static void sh_busy(void) { usb_poll(); }
static uint8_t sh_peek(uint32_t addr) { return *(const volatile uint8_t *)addr; }
#define SH_VERSION_TEXT "DipStick " DT_FV2_VERSION
#include "shell.c"
// The PC sent a command and it is about to run: PC CONNECTED takes the screen (dt_ui.c)
static void pc_command_seen(void) { dt_pc_command(sh_line); }
#endif

static void drive_sector(uint32_t sector, uint8_t *buf) { spi_flash_read(sector * 512u, buf, 512); }

//------------------------------------------------------------------------------
#define SCB_ICSR     REG(0xE000ED04)
#define SCB_VTOR     REG(0xE000ED08)
#define SCB_ICSR     REG(0xE000ED04)
#define SYST_CSR     REG(0xE000E010)
#define NVIC_ICER(n) REG(0xE000E180 + 4 * (n))
#define NVIC_ICPR(n) REG(0xE000E280 + 4 * (n))

static void stop(const char *a, const char *b) {
#ifdef DT_FV2_USB
  __asm volatile ("cpsid i");   /* nothing interrupts the last screen, and its wait no longer serves the USB port: */
  usb_halt();                   /* whatever stopped the firmware may have been there */
#endif
  fill(0, 0, LCD_W, LCD_H, C_BG);
  text(LCD_W / 2, 320, &dt_font_big, C_BAD, C_BG, 1, a);
  text(LCD_W / 2, 370, &dt_font_body, C_TEXT, C_BG, 1, b);
  text(LCD_W / 2, 440, &dt_font_body, C_MUTED, C_BG, 1, CN("To go back to stock: power on holding the middle button", "恢复原厂固件：按住中间键开机"));
  text(LCD_W / 2, 466, &dt_font_body, C_MUTED, C_BG, 1, CN("and copy the stock update.bin to the drive.", "并将原厂 update.bin 复制到该盘符。"));
  for (;;) delay_ms(100);
}

#if defined(DT_FV2_REVC) || !defined(DT_FV3)
// The processor hit a fault (startup.c comes here on a fresh stack): show where, to be photographed
#ifdef DT_FV2_REVC
__attribute__((noreturn)) void fault_show(const uint32_t *frame) {
  uint32_t pc = 0; int valid = (uint32_t)frame >= 0x20000000u && (uint32_t)frame <= 0x2000FFE0u;
  if (valid) pc = frame[6];
#else   // Rev.D: startup.c has already read the address from the old stack
__attribute__((noreturn)) void fault_show_pc(uint32_t pc, int valid) {
#endif
  char b[32] = "at ", *p = b + 3;
  if (valid) p = fmt_hex(p, pc, 8);
  memcpy(p, "  cause ", 8);
  fmt_hex(p + 8, REG(0xE000ED28), 8);
  stop(CN("DipStick crashed", "DipStick 崩溃"), b);
  for (;;) {}
}
#endif

int main(void) {
  __asm volatile ("cpsid i");
  for (int n = 0; n < 3; n++) { NVIC_ICER(n) = 0xFFFFFFFF; NVIC_ICPR(n) = 0xFFFFFFFF; }
#ifdef DT_FV2_USB
  // Nothing left pending from the bootloader (SysTick, PendSV): interrupts come on for the USB port,
  // and one of these would be taken first (slagathor34's Rev.D start; seen on a Rev.C unit)
  SCB_ICSR = (1u << 25) | (1u << 27);
#endif
  SYST_CSR = 0;
  SCB_ICSR = (1u << 25) | (1u << 27);       // nothing left pending from the bootloader (SysTick, PendSV)
  SCB_VTOR = 0x08010000;
  __asm volatile ("dsb\n isb");
  int xtal = hw_clock_init();
  hw_gpio_init();
#if defined(DT_FV2) && !defined(DT_FV2_REVC) && !defined(DT_FV3) && !defined(DT_F1)
  delay_ms(2);                              // the key's pull-down has settled
  safe_start = (buttons() & BTN_LEFT) != 0;
#endif
  lcd_init();
  dt_fv2_set_lcd(lcd_id);
#if defined(DT_FV2) && !defined(DT_FV2_REVC) && !defined(DT_FV3) && !defined(DT_F1)
  revd_mirror = lcd_id[0] == 0x00 && lcd_id[1] == 0x80 && lcd_id[2] == 0x00;
#endif
  time_init();
  bat_init();
  touch_init();
  fill(0, 0, LCD_W, LCD_H, C_BG);
  if (!xtal) stop(CN("Clock crystal not running", "晶振未起振"), CN("DipStick cannot measure without it.", "没有它 DipStick 无法测量。"));
  text(LCD_W / 2, 380, &dt_font_big, C_ACCENT, C_BG, 1, "DipStick");
  int rf = rf_init();
  if (!(rf & RF_ADC_RUNNING)) stop(CN("Receiver sampling did not start", "接收机采样未启动"), CN("Please report this.", "请报告此问题。"));
#ifdef DT_FV3                               // never run on a real unit: say what was found, for reports
  text(LCD_W / 2, 440, &dt_font_body, C_MUTED, C_BG, 1, CN("Experimental build for the NanoVNA-F V3", "NanoVNA-F V3 实验版"));
  text(LCD_W / 2, 466, &dt_font_body, C_TEXT, C_BG, 1, rf_v3_lmx() ? CN("Synthesizers: LMX type", "本振芯片：LMX 型") : CN("Synthesizers: MAX type", "本振芯片：MAX 型"));
  if (!(rf & RF_SI5351_FOUND)) text(LCD_W / 2, 492, &dt_font_body, C_BAD, C_BG, 1, CN("Signal source does not answer", "信号源无响应"));
  delay_ms(3000);
#endif
#ifdef DT_F1                                // never run on a real unit: say so, for reports
  text(LCD_W / 2, 440, &dt_font_body, C_MUTED, C_BG, 1, "Experimental build for the original NanoVNA-F");
  { // signal levels at 10 MHz, for reports: both should be well above the noise with nothing connected
    rf_meas_t m; char b[48], *p = b;
    rf_set_freq(10000000u);
    rf_measure(&m, 480);
    memcpy(p, "Signal check: ref ", 18); p += 18;
    p = fmt_int(p, (int32_t)rf_level_db(&m.ref, 480));
    memcpy(p, " dB, port ", 10); p += 10;
    p = fmt_int(p, (int32_t)rf_level_db(&m.dut, 480));
    memcpy(p, " dB", 4);
    text(LCD_W / 2, 466, &dt_font_body, m.ok ? C_TEXT : C_BAD, C_BG, 1, m.ok ? b : "Signal check: no samples");
  }
  delay_ms(4000);
#elif !defined(DT_FV3)
  if (!(rf & RF_SI5351_FOUND)) {            // carry on: the screens can still be tried
    text(LCD_W / 2, 440, &dt_font_body, C_BAD, C_BG, 1, CN("Signal source does not answer", "信号源无响应"));
    delay_ms(3000);
  }
#endif

  config_load();
  if (safe_start) {
    // Left key held at power-on: start in the plainest state, whatever is saved. Nothing is written
    // to flash here; a setting changed afterwards is saved as usual.
    config._brightness = 100;
    DT_CFG_FLAGS_RAW &= (uint8_t)~0x01;     // DT_FLAG_ROT_ALT: screen the usual way up
    text(LCD_W / 2, 440, &dt_font_body, C_ACCENT, C_BG, 1, CN("Safe start", "安全启动"));
    text(LCD_W / 2, 466, &dt_font_body, C_TEXT, C_BG, 1, CN("Full brightness, screen upright.", "最大亮度，屏幕正置。"));
    text(LCD_W / 2, 492, &dt_font_body, C_MUTED, C_BG, 1, CN("Let go of the key.", "请松开按键。"));
    for (int n = 0; n < 1000 && (buttons() & BTN_LEFT); n++) delay_ms(10);
    delay_ms(1500);
  }
#if !defined(DT_FV3) && !defined(DT_F1)
  lcd_setBrightness(config._brightness);
#endif
  if (load_properties(0)) {                 // like NanoVNA-D: start on the first saved calibration, if there is one
    set_sweep_points(101);
    frequency0 = 13825000; frequency1 = 14525000;
  }
  if (!config.touch_ok) ui_touch_cal_exec();

#if !defined(DT_FV3) && !defined(DT_F1)     // how the V3's and the original F's drive chips are wired has not been checked
  callsign_read(drive_sector, (uint8_t *)spi_buffer);
#endif
  dt_ui_start();
#ifdef DT_FV2_USB
  usb_start();                              // the console (only when running from the crystal)
  __asm volatile ("cpsie i");               // interrupts in: the USB port's is the only one enabled (usb.c)
#endif
  redraw_request = REDRAW_ALL;
  last_button = (uint16_t)get_buttons();    // a key still held from power-on is not a press
  last_button_down_ticks = now_ms();
  for (;;) {
    wdt_feed();
    bool live = U.view == V_CHECK || U.view == V_CHART || U.view == V_TUNE;
#ifdef DT_FV2_USB
    console_poll();
    if (shell_line_waiting()) { pc_command_seen(); shell_run(); dt_pc_done(now_ms()); }   // a console command runs here and nowhere else
    if (dt_pc_tick(now_ms(), usb_connected())) shell_session_end();   // 3 s after the last command, or the link down: the screen comes back
    bool completed = (shell_paused || dt_pc_active() || !live) ? false : sweep(true);
#else
    bool completed = live ? sweep(true) : false;
#endif
    if (completed) dt_sweep_fresh = true;  // before dt_ui_input(), which may change what is swept
    if (!live) chThdSleepMilliseconds(10);
    input_poll();
    dt_ui_input();
    operation_requested = OP_NONE;
    if (completed) redraw_request |= REDRAW_PLOT;
    redraw_request |= REDRAW_BATTERY;
    if (dt_ui_draw(redraw_request)) redraw_request = 0;
  }
}
