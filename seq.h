// sequencer related definitions and structures
// external clock version: ticks are locked to incoming pulses, no free-running tempo estimate

#define NTRACKS 8            // we have 8 track sequences
#define MAX_SEQ_STEPS 16     // up to 16 step sequencer
#define DEFAULT_SEQ_STEPS 16 // up to 16 step sequencer
#define DEFAULT_VELOCITY_ON 100
#define DEFAULT_DIVIDER 6    // clock divider for 16th notes

#define TEMPO 120            // default tempo
#define PPQN 24              // internal clocks per quarter note
#define NOTE_DURATION (PPQN/6) // sixteenth note duration
#define CLOCKPULSE 15        // duration of clock out pulse in ms

// ---- external clock settings ----
#define EXT_PPQN 2           // pulses per quarter note arriving on CLOCKIN. Must divide PPQN: 1,2,3,4,6,8,12,24
#define CLOCKOUT_PPQN 2      // pulses per quarter note sent on CLOCKOUT. Must divide PPQN
#define TICKS_PER_PULSE (PPQN / EXT_PPQN)   // internal ticks fired for each external pulse
#define CLOCKIN_EDGE RISING  // use FALLING if your input stage inverts
#define EXT_MIN_GAP_US 1000  // ignore edges closer together than this (ringing/noise)
#define EXT_MAX_PERIOD_US 2000000UL // pulses further apart than this are not treated as a clock

int16_t bpm = TEMPO;

// table of 24 ppqn clock dividers for 4/4 time 1/32,1/16,1/8,1/4,1/2,1 bar,2 bars,4 bars
int16_t divtable[] = {3,6,12,24,48,96,192,384};

// all of the sequencers use the same data structure even though the data may be different in each case
// clocks are setup for 24ppqn MIDI clock
// note that there are two threads of execution running on the two Pico cores - UI and note handling
// must be careful about editing items that are used by the 2nd Pico core for note timing etc

struct sequencer {
  uint8_t note[MAX_SEQ_STEPS];        // MIDI note 64= nominal pitch, +- 1 octave range
  uint8_t velocity[MAX_SEQ_STEPS];    // MIDI velocity 0-127. velocity 0 = no note
  uint8_t probability[MAX_SEQ_STEPS]; // probability of playing 127=always play, 0 = don't play
  int16_t index;       // index of step we are on
  int16_t divider;     // clock rate divider - lookup via table
  int16_t clockticks;  // clock counter
  bool enabled;        // true when playing
};

// notes are stored as offsets from the root
sequencer seq[NTRACKS] = {
  60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60, // initial notes - if sample is C3 pitch will be correct
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // initial velocities
  127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127, // initial probabilities - 100%
  DEFAULT_SEQ_STEPS-1,   // step index
  DEFAULT_DIVIDER,       // clock divider    1/16
  24,                    // 24 ppqn clock
  true,                  // track enabled

  60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,
  DEFAULT_SEQ_STEPS-1,
  DEFAULT_DIVIDER,       // 1/16
  24,
  true,

  60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,
  DEFAULT_SEQ_STEPS-1,
  12,                    // 1/8
  24,
  true,

  60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,
  DEFAULT_SEQ_STEPS-1,
  24,                    // 1/4
  24,
  true,

  60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,
  DEFAULT_SEQ_STEPS-1,
  24,                    // 1/4
  24,
  true,

  60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,
  DEFAULT_SEQ_STEPS-1,
  48,                    // 1/2
  24,
  true,

  60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,
  DEFAULT_SEQ_STEPS-1,
  96,                    // 1 bar
  24,
  true,

  60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,
  DEFAULT_SEQ_STEPS-1,
  192,                   // 2 bars
  24,
  true,
};

// clock all the sequencers
// clockperiod is the period of the 24ppqn clock - used for calculating gate times etc - not used as yet
// it loops thru all tracks looking for events to process
// MUST only be called from the main loop (it uses idleOtherCore), never from an interrupt
void clocktick (long clockperiod) {
  for (uint8_t track=0; track<NTRACKS;++track) {
    --seq[track].clockticks;
    if (seq[track].clockticks <1) { // clock has counted down, do next step
      seq[track].clockticks = seq[track].divider; // reset the clock counter
      ++seq[track].index;
      if ((seq[track].index) >= DEFAULT_SEQ_STEPS) seq[track].index=0; // restart the sequence
      if (seq[track].enabled && (seq[track].velocity[seq[track].index] > 0)) { // velocity > 0 is a note on
        if (random(0,122) < seq[track].probability[seq[track].index]) { // probability threshold for 100% is a little lower - allows for a bit of slop in the pot
          voice[track].level=seq[track].velocity[seq[track].index]; // set the volume level
          voice[track].sampleincrement=pitchtable[seq[track].note[seq[track].index]-60+12]; // look up sample increment to get the pitch for the sample
          rp2040.idleOtherCore(); // stop other core because it modifies sampleindex as well
          voice[track].sampleindex=0; // trigger sample for this track
          rp2040.resumeOtherCore();
        }
      }
    }
  }
}

// sync all the sequencers by resetting their clocks (keeps step positions)
void sync_sequencers(void) {
  for (uint8_t track=0; track<NTRACKS;++track) {
    seq[track].clockticks = 1; // set the clock counter so it will roll over
  }
}

// sync all the sequencers: next tick restarts every track at step 0
void sync_sequencers_and_indexes(void) {
  for (uint8_t track=0; track<NTRACKS;++track) {
    seq[track].clockticks = 1;
    seq[track].index = DEFAULT_SEQ_STEPS; // incremented and wrapped to 0 on next tick
  }
}

// ---------------------------------------------------------------------------
// tick generation shared by internal and external clock
// ---------------------------------------------------------------------------
static uint8_t  out_ticks = 0;        // counts ticks for CLOCKOUT
static uint32_t clockout_timer = 0;   // ms timestamp when CLOCKOUT went high

static void do_tick(long period_ms) {
  clocktick(period_ms);
  if (out_ticks == 0) {               // CLOCKOUT pulse every PPQN/CLOCKOUT_PPQN ticks
    digitalWrite(CLOCKOUT, 1);
    clockout_timer = millis();
  }
  if (++out_ticks >= (PPQN / CLOCKOUT_PPQN)) out_ticks = 0;
}

// ---------------------------------------------------------------------------
// external clock
// the ISR does nothing but timestamp and count; all sequencer work happens in do_ext_clock()
// ---------------------------------------------------------------------------
volatile uint32_t ext_count = 0;      // written only by the ISR
volatile uint32_t ext_time_us = 0;    // written only by the ISR
static uint32_t ext_handled = 0;      // pulses already processed
static uint32_t ext_last_us = 0;      // time of the last processed pulse
static uint32_t ext_period_us = 0;    // smoothed pulse period
static uint8_t  ext_sub = TICKS_PER_PULSE; // ticks already fired for the current pulse
static bool     ext_active = false;
static bool     ext_have_last = false; // true once we have a timestamp to measure a period against
static bool     int_resync = true;    // internal clock must restart its timebase

void clockin_isr(void) {
  uint32_t now = micros();
  if ((now - ext_time_us) < EXT_MIN_GAP_US) return;
  ext_time_us = now;
  ext_count = ext_count + 1;
}

// returns true while an external clock is driving the sequencer
bool do_ext_clock(void) {
  uint32_t count, t;
  noInterrupts(); count = ext_count; t = ext_time_us; interrupts();
  uint32_t now = micros();            // read after t so now >= t

  uint32_t pulses = count - ext_handled;
  if (pulses) {
    ext_handled = count;
    uint32_t p = (t - ext_last_us) / pulses;   // period per pulse
    bool first = !ext_have_last;               // no earlier pulse to measure against
    ext_last_us = t;
    ext_have_last = true;

    if (first) {
      // just remember this pulse; a period needs two edges
    } else if (p < EXT_MAX_PERIOD_US) {
      // light smoothing, but follow a large tempo jump (>25%) immediately
      uint32_t diff = (p > ext_period_us) ? (p - ext_period_us) : (ext_period_us - p);
      ext_period_us = (ext_period_us && diff < ext_period_us / 4) ? (ext_period_us * 3 + p) / 4 : p;

      if (!ext_active) {              // clock just appeared: start all tracks on this pulse
        ext_active = true;
        sync_sequencers_and_indexes();
        out_ticks = 0;
        ext_sub = TICKS_PER_PULSE;
        pulses = 1;
      }

      // keep the tick count exact: finish the previous pulse, then any pulses we missed
      while (ext_sub < TICKS_PER_PULSE) { do_tick(ext_period_us / TICKS_PER_PULSE / 1000); ++ext_sub; }
      for (uint32_t i = 1; i < pulses; ++i)
        for (uint8_t k = 0; k < TICKS_PER_PULSE; ++k) do_tick(ext_period_us / TICKS_PER_PULSE / 1000);
      do_tick(ext_period_us / TICKS_PER_PULSE / 1000); // first tick lands exactly on the pulse
      ext_sub = 1;

      // follow the external tempo so display and internal fallback stay sensible
      uint32_t newbpm = 60000000UL / (ext_period_us * EXT_PPQN);
      if (newbpm >= 30 && newbpm <= 400 && abs((int32_t)newbpm - bpm) > 1) bpm = newbpm;
    } else {
      ext_active = false; ext_period_us = 0;   // too slow to be a clock
    }
  }

  if (ext_active) {
    int_resync = true;
    if ((now - ext_last_us) > ext_period_us * 2) {   // clock stopped -> back to internal
      ext_active = false; ext_period_us = 0; ext_have_last = false;
    } else {
      // spread the remaining ticks evenly across the measured period
      while (ext_sub < TICKS_PER_PULSE &&
             (now - ext_last_us) >= (ext_period_us * ext_sub) / TICKS_PER_PULSE) {
        do_tick(ext_period_us / TICKS_PER_PULSE / 1000);
        ++ext_sub;
      }
    }
  }
  return ext_active;
}

// ---------------------------------------------------------------------------
// internal clock - microsecond timebase, accumulates the period so there is no drift
// ---------------------------------------------------------------------------
static uint32_t int_next_us = 0;

void do_clocks_int(void) {
  uint32_t now = micros();
  uint32_t b = (bpm < 20) ? 20 : bpm;
  uint32_t period_us = 60000000UL / (b * PPQN);

  if (int_resync) { int_next_us = now; int_resync = false; }

  int32_t late = (int32_t)(now - int_next_us);
  if (late >= 0) {
    if (late > (int32_t)(period_us * 4)) int_next_us = now;   // fell far behind, don't burst
    int_next_us += period_us;
    do_tick(period_us / 1000);
  }
}

// must be called regularly for sequencer to run
void do_clocks(void) {
  if (!do_ext_clock()) do_clocks_int();
  if ((millis() - clockout_timer) > CLOCKPULSE) digitalWrite(CLOCKOUT, 0); // external clock low
}