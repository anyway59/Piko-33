// clockin.h - external pulse clock-in for Piko-33 (port of pikocore clock-in, MIDI_IN_ENABLED==0)
#ifndef CLOCKIN_H
#define CLOCKIN_H

#define CLOCKIN_ENABLED          1
#define CLOCKIN_DEBUG            0     // 0 off, 1 events + 1 Hz status, 2 + every pulse, 3 + every tick
#define CLOCKIN_USE_ISR          1     // 1 = GPIO interrupt timestamps pulses, 0 = poll in loop() like pikocore
#define CLOCKIN_PULSES_PER_BEAT  2     // pikocore: 1 pulse = 1 eighth note
#define CLOCKIN_TICKS_PER_BEAT   NOTE_DURATION   // what do_clocks() uses today
#define CLOCKIN_TICKS_PER_PULSE  (CLOCKIN_TICKS_PER_BEAT / CLOCKIN_PULSES_PER_BEAT)
static_assert((CLOCKIN_TICKS_PER_BEAT % CLOCKIN_PULSES_PER_BEAT) == 0, "ticks per beat must be a multiple of pulses per beat");
#define CLOCKIN_TIMEOUT_US       550000UL  // = pikocore clock_sync_ms > 10000 (~0.55 s): gap => reset / clock lost
#define CLOCKIN_LOCKOUT_US       20000UL   // ISR ignores edges this soon after an accepted edge (ringing/bounce); first edge wins
#define CLOCKIN_MIN_GAP_US       10000UL   // second-level glitch filter on accepted pulses (pikocore has neither)
#define CLOCKIN_BPM_MAX          360       // pikocore param_set_bpm() ignores > 360
#define CLOCKIN_AVG_N            5         // pikocore RunningAverage ra.Init(5)
#define CLOCKIN_BPM_TRIM         0.0f      // pikocore subtracts 7 bpm; our sub-tick cap makes this optional
#define CLOCKIN_LOSS_MODE        0         // 0 = revert to internal clock, 1 = freeze (pikocore behaviour)
#define CLOCKIN_RESTART_ON_GAP   1         // pikocore btn_reset: first pulse after a gap restarts the pattern
#define CLOCKIN_REVERT_KEEP_TEMPO 0        // 1 = on loss, internal bpm := last external bpm
#define CLOCKIN_WATCH_BPM        1         // log every change of the internal bpm (finds who overwrites it)
#define CLOCKIN_FLUSH_PCT        0         // 0 = off; e.g. 20 = flush average if a gap jumps >20 %

enum { CI_INTERNAL = 0, CI_LOCKED = 1 };

volatile uint32_t ci_isr_us = 0, ci_isr_count = 0, ci_isr_rej = 0, ci_isr_rej_max = 0;
uint8_t  ci_state = CI_INTERNAL;
uint32_t ci_seen = 0, ci_last_us = 0, ci_pulse_us = 0, ci_gap_us = 0;
bool     ci_have_last = false, ci_lost_flagged = false;
float    ci_ring[CLOCKIN_AVG_N];
uint8_t  ci_ring_n = 0, ci_ring_i = 0;
float    ci_bpm = 0;
uint32_t ci_tick_us = 0;
uint8_t  ci_sub_next = CLOCKIN_TICKS_PER_PULSE;
uint32_t ci_pulses = 0, ci_resets = 0, ci_glitches = 0, ci_missed = 0, ci_lost = 0, ci_over = 0, ci_lat_max = 0;
uint32_t ci_status_ms = 0;
int16_t  ci_user_bpm = 120, ci_bpm_seen = 120;   // tempo to return to after a revert

#if CLOCKIN_DEBUG >= 1
#define CI_LOG(...)  Serial.printf(__VA_ARGS__)
#else
#define CI_LOG(...)
#endif
#if CLOCKIN_DEBUG >= 2
#define CI_LOG2(...) Serial.printf(__VA_ARGS__)
#else
#define CI_LOG2(...)
#endif
#if CLOCKIN_DEBUG >= 3
#define CI_LOG3(...) Serial.printf(__VA_ARGS__)
#else
#define CI_LOG3(...)
#endif

bool clockin_is_locked(void) { return ci_state == CI_LOCKED; }

// the UI tempo range is 50..305; anything else is a bug elsewhere, never let it reach the clock
static int16_t ci_safe_bpm(int16_t b) { return (b < 50) ? 50 : (b > 305 ? 305 : b); }

static uint32_t ci_tick_us_from_bpm(float b) {
  return (uint32_t)(60000000.0f / (b * CLOCKIN_TICKS_PER_BEAT));
}


// tripwire: call from anywhere; logs the first place at which `bpm` is seen to differ from last time
void clockin_bpm_check(const char* where) {
#if CLOCKIN_WATCH_BPM && CLOCKIN_DEBUG >= 1
  if (bpm != ci_bpm_seen) {
    CI_LOG("[CI] BPM CHANGED %d -> %d at '%s' state=%s shift=%d pot2=%d lock2=%d\n", ci_bpm_seen, bpm, where,
           ci_state == CI_LOCKED ? "LOCKED" : "INTERNAL", (int)button[SHIFT], (int)potvalue[2], (int)potlock[2]);
    ci_bpm_seen = bpm;
  }
#endif
}

// call as the first line of display_value(): shows who puts something on the LEDs and what
void clockin_trace_display(int16_t value, int32_t time, int16_t blinks) {
#if CLOCKIN_WATCH_BPM && CLOCKIN_DEBUG >= 1
  CI_LOG("[CI] display_value(value=%d time=%ld blinks=%d) state=%s bpm=%d shift=%d\n", value, (long)time, blinks,
         ci_state == CI_LOCKED ? "LOCKED" : "INTERNAL", bpm, (int)button[SHIFT]);
#endif
}

// edge filter shared by the ISR and the polling route: the FIRST edge of a burst is the pulse,
// later edges inside the lockout are ringing/bounce and are counted but discarded
static inline void ci_edge(void) {
  uint32_t now = micros();
  uint32_t dt = now - ci_isr_us;
  if (ci_isr_count && dt < CLOCKIN_LOCKOUT_US) { ci_isr_rej++; if (dt > ci_isr_rej_max) ci_isr_rej_max = dt; return; }
  ci_isr_us = now; ci_isr_count++;
}
void clockin_isr(void) { ci_edge(); }

#if !CLOCKIN_USE_ISR
static uint8_t ci_pin_last = 0;
static void ci_poll(void) {
  uint8_t p = !digitalRead(CLOCKIN);          // same inversion as pikocore: 1 - gpio_get()
  if (p && !ci_pin_last) ci_edge();
  ci_pin_last = p;
}
#endif

void clockin_init(void) {
  ci_user_bpm = ci_safe_bpm(bpm);
  ci_bpm_seen = bpm;                      // raw value: the watchdog reports any later change
  pinMode(CLOCKIN, INPUT_PULLDOWN);
  delay(5);
  int idle = digitalRead(CLOCKIN);
#if !CLOCKIN_USE_ISR
  ci_pin_last = !idle;                          // avoid the boot-time phantom edge
#endif
  CI_LOG("[CI] init pin=GP%d idle_level=%d (expect 1: idle-high, pulse = falling edge) mode=%s ppb=%d tpb=%d tpp=%d "
         "timeout=%luus lockout=%luus min_gap=%luus avgN=%d trim=%.1f loss=%s bpm_at_boot=%d\n",
         CLOCKIN, idle, CLOCKIN_USE_ISR ? "ISR" : "POLL", CLOCKIN_PULSES_PER_BEAT, CLOCKIN_TICKS_PER_BEAT,
         CLOCKIN_TICKS_PER_PULSE, (unsigned long)CLOCKIN_TIMEOUT_US, (unsigned long)CLOCKIN_LOCKOUT_US, (unsigned long)CLOCKIN_MIN_GAP_US,
         CLOCKIN_AVG_N, (double)CLOCKIN_BPM_TRIM, CLOCKIN_LOSS_MODE ? "FREEZE" : "REVERT", bpm);
  if (idle == 0)
    CI_LOG("[CI] WARNING: pin idles LOW. Pikocore hardware idles HIGH. Wrong pin, or polarity differs.\n");
#if CLOCKIN_USE_ISR
  attachInterrupt(digitalPinToInterrupt(CLOCKIN), clockin_isr, FALLING);
#endif
}

static void ci_on_pulse(uint32_t t_us, uint32_t n_in_batch) {
  uint32_t lat = micros() - t_us;
  if (lat > ci_lat_max) ci_lat_max = lat;
  uint32_t gap = t_us - ci_last_us;
  bool first = !ci_have_last || gap > CLOCKIN_TIMEOUT_US;
  if (!first) {
    if (n_in_batch > 1) gap /= n_in_batch;       // pulses missed by a stalled loop(): assume even spacing
    if (gap < CLOCKIN_MIN_GAP_US) { ci_glitches++; CI_LOG("[CI] glitch: gap=%luus rejected\n", (unsigned long)gap); return; }
  }
  float bpm_in = 0;
  ci_last_us = t_us;
  ci_have_last = true;
  ci_lost_flagged = false;
  ci_gap_us = gap;

  if (first) {
    ci_resets++;
    ci_ring_n = ci_ring_i = 0;
    if (ci_state == CI_INTERNAL) CI_LOG("[CI] LOCK: first pulse (gap=%luus) -> EXTERNAL, provisional bpm=%d\n", (unsigned long)gap, bpm);
    else CI_LOG("[CI] RESET: pulse after long gap (%luus)\n", (unsigned long)gap);
    if (ci_state == CI_INTERNAL) ci_user_bpm = ci_safe_bpm(bpm);   // remember the tempo to return to
    ci_state = CI_LOCKED;
    if (ci_bpm <= 0) ci_bpm = ci_user_bpm;
    ci_tick_us = ci_tick_us_from_bpm(ci_bpm - CLOCKIN_BPM_TRIM);
#if CLOCKIN_RESTART_ON_GAP
    restart_sequencers();
#endif
  } else {
    bpm_in = 60000000.0f / ((float)gap * CLOCKIN_PULSES_PER_BEAT);
    if (bpm_in > CLOCKIN_BPM_MAX) {
      ci_over++;
      CI_LOG("[CI] bpm_in=%.1f > %d: pulse used for sync, bpm not updated\n", (double)bpm_in, CLOCKIN_BPM_MAX);
    } else {
#if CLOCKIN_FLUSH_PCT > 0
      if (ci_ring_n > 0 && fabsf(bpm_in - ci_bpm) * 100.0f > ci_bpm * CLOCKIN_FLUSH_PCT) {
        CI_LOG("[CI] FLUSH: bpm_in=%.1f vs avg=%.1f\n", (double)bpm_in, (double)ci_bpm);
        ci_ring_n = ci_ring_i = 0;
      }
#endif
      ci_ring[ci_ring_i] = bpm_in;
      ci_ring_i = (ci_ring_i + 1) % CLOCKIN_AVG_N;
      if (ci_ring_n < CLOCKIN_AVG_N) ci_ring_n++;
      float s = 0; for (uint8_t i = 0; i < ci_ring_n; i++) s += ci_ring[i];
      ci_bpm = s / ci_ring_n;
      ci_tick_us = ci_tick_us_from_bpm(ci_bpm - CLOCKIN_BPM_TRIM);
    }
  }
  ci_pulses++;
  ci_pulse_us = t_us;
  ci_sub_next = 1;
  fire_tick((long)(ci_tick_us / 1000));          // tick first, log afterwards
  clockin_bpm_check("after-pulse-tick");
  // Stop-and-wait: first incoming pulse clears the flag
  if (stop_and_wait) {
    stop_and_wait = 0;
    CI_LOG("[CI] stop-and-wait cleared by pulse #%lu\n", (unsigned long)ci_pulses);
  }
  if (!first)
    CI_LOG2("[CI] pulse #%lu gap=%luus bpm_in=%.1f avg=%.1f (n=%d) tick=%luus lat=%luus\n", (unsigned long)ci_pulses,
            (unsigned long)gap, (double)bpm_in, (double)ci_bpm, ci_ring_n, (unsigned long)ci_tick_us, (unsigned long)lat);
  CI_LOG3("[CI] tick 0 (pulse) lat=%luus\n", (unsigned long)lat);
}

bool clockin_service(void) {
#if !CLOCKIN_USE_ISR
  ci_poll();
#endif
  clockin_bpm_check("service-top");
  uint32_t cnt, t;
  noInterrupts(); cnt = ci_isr_count; t = ci_isr_us; interrupts();
  if (cnt != ci_seen) {
    uint32_t n = cnt - ci_seen;
    if (n > 1) { ci_missed += n - 1; CI_LOG("[CI] MISSED %lu pulse(s): loop() stalled\n", (unsigned long)(n - 1)); }
    ci_seen = cnt;
    ci_on_pulse(t, n);
  }
  if (ci_state == CI_LOCKED) {
    while (ci_sub_next < CLOCKIN_TICKS_PER_PULSE) {
      uint32_t due = ci_pulse_us + (uint32_t)ci_sub_next * ci_tick_us;
      int32_t late = (int32_t)(micros() - due);
      if (late < 0) break;
      fire_tick((long)(ci_tick_us / 1000));
      clockin_bpm_check("after-sub-tick");
      CI_LOG3("[CI] tick %d (sub) late=%ldus\n", ci_sub_next, (long)late);
      ci_sub_next++;
    }
    if (!ci_lost_flagged && (uint32_t)(micros() - ci_last_us) > CLOCKIN_TIMEOUT_US) {
      ci_lost_flagged = true;
      ci_lost++;
#if CLOCKIN_LOSS_MODE == 0
      CI_LOG("[CI] LOST: no pulse for >%luus (pulses=%lu, last avg=%.1f) -> INTERNAL, user bpm=%d\n",
             (unsigned long)CLOCKIN_TIMEOUT_US, (unsigned long)ci_pulses, (double)ci_bpm, ci_user_bpm);
#if CLOCKIN_REVERT_KEEP_TEMPO
      bpm = ci_safe_bpm((int16_t)(ci_bpm + 0.5f));
#else
      if (bpm != ci_user_bpm) CI_LOG("[CI] bpm was %d at revert, restoring %d\n", bpm, ci_user_bpm);
      bpm = ci_user_bpm;
#endif
      ci_state = CI_INTERNAL;
      clocktimer = millis();
#else
      CI_LOG("[CI] LOST: frozen until clock returns (pikocore behaviour)\n");
#endif
    }
  }
#if CLOCKIN_DEBUG >= 1
  if (millis() - ci_status_ms >= (ci_state == CI_LOCKED ? 1000UL : 10000UL)) {   // 1 Hz locked, 0.1 Hz idle
    ci_status_ms = millis();
    if (ci_state == CI_LOCKED || ci_pulses)
      CI_LOG("[CI] status state=%s pulses=%lu isr=%lu missed=%lu glitch=%lu rej=%lu rejmax=%luus resets=%lu lost=%lu gap=%luus avg=%.1f latmax=%luus bpm_int=%d\n",
             ci_state == CI_LOCKED ? "LOCKED" : "INTERNAL", (unsigned long)ci_pulses, (unsigned long)ci_isr_count,
             (unsigned long)ci_missed, (unsigned long)ci_glitches, (unsigned long)ci_isr_rej, (unsigned long)ci_isr_rej_max, (unsigned long)ci_resets, (unsigned long)ci_lost,
             (unsigned long)ci_gap_us, (double)ci_bpm, (unsigned long)ci_lat_max, bpm);
    ci_lat_max = 0; ci_isr_rej_max = 0;
  }
#endif
  return ci_state == CI_LOCKED || (CLOCKIN_LOSS_MODE == 1 && ci_have_last);
}
#endif
