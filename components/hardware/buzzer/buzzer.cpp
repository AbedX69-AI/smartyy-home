/**
 * @file buzzer.cpp
 * @brief Passive piezo buzzer driver implementation (ESP-IDF).
 *
 * @details
 * Implements PWM-based buzzer control using LEDC peripheral.
 * All timed sounds use background FreeRTOS tasks for non-blocking playback.
 * 
 * THREAD SAFETY:
 * This implementation uses graceful task termination to prevent mutex deadlocks.
 * Instead of calling vTaskDelete() on running tasks (which could be holding the
 * mutex), we set a stopRequested flag and wait for the task to exit cleanly.
 */

/*
 * =============================================================================
 * BEGINNER'S GUIDE: HOW THIS IMPLEMENTATION WORKS
 * =============================================================================
 * 
 * The buzzer driver has two layers:
 * 
 * LOW LEVEL (talks to hardware):
 *     setOutput(frequency, duty) → Configures LEDC PWM output
 *     
 *     This is what actually makes the buzzer vibrate.
 *     frequency = pitch (how many times per second)
 *     duty = volume (how wide the ON pulse is)
 * 
 * HIGH LEVEL (user-facing API):
 *     tone()      → Starts a sound for a duration
 *     sweepLog()  → Smoothly changes frequency over time
 *     beep()      → Pre-configured short beep
 *     etc.
 * 
 * =============================================================================
 * NON-BLOCKING DESIGN: HOW BACKGROUND TASKS WORK
 * =============================================================================
 * 
 * When you call buzzer.tone(1000, 500, 50), here's what happens:
 * 
 *     YOUR CODE                    BACKGROUND TASK
 *     ─────────                    ───────────────
 *     tone(1000, 500, 50)
 *       │ Set LEDC to 1kHz
 *       │ Create background task ──────► Task starts
 *       │ Return immediately              │
 *       ▼                                 │ Check stopRequested (false)
 *     doOtherStuff()                      │ vTaskDelay(some ms)
 *     moreWork()                          │ Check stopRequested (false)
 *     evenMoreWork()                      │ ... continues ...
 *       │                                 ▼
 *       │                           Stop LEDC (silence)
 *       │                           taskHandle = NULL
 *       │                           Delete self
 *       ▼
 *     keepGoing()
 * 
 * =============================================================================
 * GRACEFUL TASK TERMINATION (THE KEY FIX)
 * =============================================================================
 * 
 * PROBLEM with vTaskDelete():
 * 
 *     Main:   xSemaphoreTake(mutex)
 *     Main:   vTaskDelete(taskHandle)   ← Task might hold mutex!
 *     Main:   xSemaphoreGive(mutex)
 *     Main:   xSemaphoreTake(mutex)     ← DEADLOCK! Mutex is orphaned!
 * 
 * SOLUTION with stopRequested flag:
 * 
 *     Main:   xSemaphoreTake(mutex)
 *     Main:   stopRequested = true      ← Signal task to stop
 *     Main:   xSemaphoreGive(mutex)     ← Release mutex
 *     Main:   wait for taskHandle == NULL
 *     Task:   sees stopRequested == true
 *     Task:   releases any mutex it holds
 *     Task:   taskHandle = NULL
 *     Task:   vTaskDelete(NULL)         ← Task deletes ITSELF
 *     Main:   continues safely
 * 
 * =============================================================================
 * THREAD SAFETY
 * =============================================================================
 * 
 * Multiple FreeRTOS tasks might call buzzer functions at the same time.
 * A mutex prevents them from corrupting the internal state.
 * 
 * The stopRequested flag is marked 'volatile' so the compiler doesn't
 * optimize away reads - the task MUST see updates from other threads.
 * 
 * =============================================================================
 */

#include "buzzer.h"
#include <esp_log.h>
#include <math.h>
#include <string.h>

static const char* TAG = "Buzzer";

/*
 * =============================================================================
 * LEDC HARDWARE CONFIGURATION
 * =============================================================================
 * 
 * These defines configure which LEDC resources the buzzer uses.
 * If you have conflicts with other PWM drivers (LEDs, motors), change these.
 */

#define BUZZER_LEDC_MODE       LEDC_LOW_SPEED_MODE  // Works on all ESP32 variants
#define BUZZER_LEDC_TIMER      LEDC_TIMER_0
#define BUZZER_LEDC_CHANNEL    LEDC_CHANNEL_0
#define BUZZER_DUTY_RESOLUTION LEDC_TIMER_10_BIT  // 0-1023 range
#define BUZZER_MAX_DUTY        1023               // 10-bit max
#define BUZZER_DEFAULT_FREQ_HZ 1000               // Initial frequency

#define BUZZER_TASK_STACK    2048  // Stack size for background tasks
#define BUZZER_TASK_PRIORITY 5     // Above normal priority

// Timeout for waiting for task to stop gracefully (in ticks)
#define BUZZER_STOP_TIMEOUT_MS 100

/*
 * =============================================================================
 * INTERNAL STRUCTS: PARAMETERS FOR BACKGROUND TASKS
 * =============================================================================
 * 
 * These are heap-allocated, passed to tasks, and freed by the tasks.
 * They include a pointer back to the Buzzer instance so the static
 * task functions can access instance methods.
 */

struct SweepParams {
    Buzzer* self;  // Pointer back to the Buzzer instance
    uint32_t startHz;
    uint32_t endHz;
    uint32_t durationMs;
    uint8_t volume;
    uint32_t stepMs;
};

struct MelodyParams {
    Buzzer* self;       // Pointer back to the Buzzer instance
    BuzzerNote* notes;  // Heap-allocated copy of the melody
    int count;
    uint16_t gapMs;
};

/*
 * Simple struct to pass both 'this' pointer and duration to tone task.
 */
struct ToneParams {
    Buzzer* self;
    uint32_t durationMs;
};

/* ============================= Constructor / Destructor ============================= */

/**
 * @brief Construct a Buzzer instance.
 */
Buzzer::Buzzer(gpio_num_t pin)
    : _pin(pin), _initialized(false), _task_handle(NULL), _mutex(NULL), _stop_requested(false) {
    // Nothing else - init() sets up hardware
}

/**
 * @brief Destructor.
 */
Buzzer::~Buzzer() {
    if (_initialized) {
        stop();
    }
    if (_mutex != NULL) {
        vSemaphoreDelete(_mutex);
        _mutex = NULL;
    }
}

/* ============================= Initialization ============================= */

/**
 * @brief Initialize LEDC hardware.
 */
bool Buzzer::init() {
    ESP_LOGI(TAG, "Initializing buzzer on GPIO %d", pin);

    /*
     * Create mutex for thread-safe access.
     */
    _mutex = xSemaphoreCreateMutex();
    if (_mutex == NULL) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return false;
    }

    /*
     * Configure LEDC timer.
     */
    ledc_timer_config_t timerCfg = {};
    timerCfg.speed_mode          = BUZZER_LEDC_MODE;
    timerCfg.timer_num           = BUZZER_LEDC_TIMER;
    timerCfg.duty_resolution     = BUZZER_DUTY_RESOLUTION;
    timerCfg.freq_hz             = BUZZER_DEFAULT_FREQ_HZ;
    timerCfg.clk_cfg             = LEDC_AUTO_CLK;

    esp_err_t ret = ledc_timer_config(&timerCfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "LEDC timer config failed: %s", esp_err_to_name(ret));
        vSemaphoreDelete(_mutex);
        _mutex = NULL;
        return false;
    }

    /*
     * Configure LEDC channel.
     * duty = 0 means no output initially (buzzer silent until tone() is called).
     */
    ledc_channel_config_t channelCfg = {};
    channelCfg.speed_mode            = BUZZER_LEDC_MODE;
    channelCfg.channel               = BUZZER_LEDC_CHANNEL;
    channelCfg.timer_sel             = BUZZER_LEDC_TIMER;
    channelCfg.intr_type             = LEDC_INTR_DISABLE;
    channelCfg.gpio_num              = _pin;
    channelCfg.duty                  = 0;
    channelCfg.hpoint                = 0;

    ret = ledc_channel_config(&channelCfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "LEDC channel config failed: %s", esp_err_to_name(ret));
        vSemaphoreDelete(_mutex);
        _mutex = NULL;
        return false;
    }

    _initialized = true;
    ESP_LOGI(TAG, "Buzzer initialized successfully");
    return true;
}

/* ============================= Internal Helpers ============================= */

/**
 * @brief Convert volume percentage to LEDC duty cycle.
 */
uint32_t Buzzer::volumeToDuty(uint8_t volume) {
    if (volume == 0)
        return 0;
    if (volume > 100)
        volume = 100;
    // 50% duty = loudest for piezo (max AC swing)
    return (uint32_t)volume * (BUZZER_MAX_DUTY / 2) / 100;
}

/**
 * @brief Set LEDC output (frequency and duty).
 */
void Buzzer::setOutput(uint32_t frequencyHz, uint32_t duty) {
    if (frequencyHz == 0 || duty == 0) {
        /* Silence: zero duty = no PWM output */
        ledc_set_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL, 0);
        ledc_update_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL);
        return;
    }

    ledc_set_freq(BUZZER_LEDC_MODE, BUZZER_LEDC_TIMER, frequencyHz);
    ledc_set_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL, duty);
    ledc_update_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL);
}

/**
 * @brief Gracefully stop current background task and silence output.
 * 
 * @note MUST be called while holding the mutex.
 */
void Buzzer::killCurrentTask() {
    if (_task_handle != NULL) {
        /*
         * GRACEFUL TERMINATION:
         * 1. Set flag telling task to stop
         * 2. Release mutex so task can proceed
         * 3. Wait for task to see flag and exit
         * 4. Re-acquire mutex
         * 5. If task didn't exit in time, force-delete it
         */
        _stop_requested = true;

        // Release mutex so the task can finish its current operation
        xSemaphoreGive(_mutex);

        // Wait for task to exit gracefully
        uint32_t waited = 0;
        while (_task_handle != NULL && waited < BUZZER_STOP_TIMEOUT_MS) {
            vTaskDelay(pdMS_TO_TICKS(5));
            waited += 5;
        }

        // Re-acquire mutex
        xSemaphoreTake(_mutex, portMAX_DELAY);

        // If task still running after timeout, force-delete it
        // This is a fallback - should rarely happen
        if (_task_handle != NULL) {
            ESP_LOGW(TAG, "Task didn't exit gracefully, forcing delete");
            vTaskDelete(_task_handle);
            _task_handle = NULL;
        }

        _stop_requested = false;
    }

    // Ensure output is silenced
    setOutput(0, 0);
}

/* ============================= Background Tasks ============================= */

/**
 * @brief Tone task: waits for duration then silences.
 */
void Buzzer::toneTask(void* pvParameters) {
    ToneParams* params  = (ToneParams*)pvParameters;
    Buzzer* self        = params->self;
    uint32_t durationMs = params->durationMs;
    delete params;

    /*
     * Instead of sleeping for the full duration, we sleep in small
     * increments and check stopRequested between each. This allows
     * quick cancellation without waiting for the full duration.
     */
    const uint32_t checkInterval = 20;  // Check every 20ms
    uint32_t elapsed             = 0;

    while (elapsed < durationMs && !self->stop_requested) {
        uint32_t sleepTime = checkInterval;
        if (elapsed + sleepTime > durationMs) {
            sleepTime = durationMs - elapsed;
        }
        vTaskDelay(pdMS_TO_TICKS(sleepTime));
        elapsed += sleepTime;
    }

    // Clean exit: silence output and clear handle
    xSemaphoreTake(self->mutex, portMAX_DELAY);
    self->setOutput(0, 0);
    self->_task_handle = NULL;
    xSemaphoreGive(self->mutex);

    vTaskDelete(NULL);
}

/**
 * @brief Sweep task: steps through frequencies using log interpolation.
 */
void Buzzer::sweepTask(void* pvParameters) {
    SweepParams* params = (SweepParams*)pvParameters;
    Buzzer* self        = params->self;

    uint32_t duty  = self->volumeToDuty(params->volume);
    uint32_t steps = params->durationMs / params->stepMs;
    float ratio    = (float)params->endHz / (float)params->startHz;

    for (uint32_t i = 0; i <= steps && !self->stop_requested; i++) {
        float t    = (float)i / (float)steps;
        float freq = (float)params->startHz * powf(ratio, t);
        self->setOutput((uint32_t)freq, duty);
        vTaskDelay(pdMS_TO_TICKS(params->stepMs));
    }

    delete params;

    xSemaphoreTake(self->mutex, portMAX_DELAY);
    self->setOutput(0, 0);
    self->_task_handle = NULL;
    xSemaphoreGive(self->mutex);

    vTaskDelete(NULL);
}

/**
 * @brief Melody task: plays notes in sequence.
 */
void Buzzer::melodyTask(void* pvParameters) {
    MelodyParams* params = (MelodyParams*)pvParameters;
    Buzzer* self         = params->self;

    for (int i = 0; i < params->count && !self->stop_requested; i++) {
        BuzzerNote* note = &params->notes[i];

        if (note->frequencyHz == 0 || note->volume == 0) {
            self->setOutput(0, 0);
        } else {
            uint32_t duty = self->volumeToDuty(note->volume);
            self->setOutput(note->frequencyHz, duty);
        }

        // Sleep in small increments to allow quick cancellation
        uint32_t elapsed = 0;
        while (elapsed < note->durationMs && !self->stop_requested) {
            uint32_t sleepTime = 20;
            if (elapsed + sleepTime > note->durationMs) {
                sleepTime = note->durationMs - elapsed;
            }
            vTaskDelay(pdMS_TO_TICKS(sleepTime));
            elapsed += sleepTime;
        }

        /* Gap between notes (silence for articulation) */
        if (params->gapMs > 0 && i < params->count - 1 && !self->stop_requested) {
            self->setOutput(0, 0);
            vTaskDelay(pdMS_TO_TICKS(params->gapMs));
        }
    }

    delete[] params->notes;
    delete params;

    xSemaphoreTake(self->mutex, portMAX_DELAY);
    self->setOutput(0, 0);
    self->_task_handle = NULL;
    xSemaphoreGive(self->mutex);

    vTaskDelete(NULL);
}

/* ============================= Public API: Core ============================= */

/**
 * @brief Play a tone.
 */
void Buzzer::tone(uint32_t frequencyHz, uint32_t durationMs, uint8_t volume) {
    if (!_initialized) {
        ESP_LOGE(TAG, "Not initialized - call init() first");
        return;
    }

    xSemaphoreTake(_mutex, portMAX_DELAY);
    killCurrentTask();

    if (frequencyHz == 0 || volume == 0) {
        xSemaphoreGive(_mutex);
        return;
    }

    uint32_t duty = volumeToDuty(volume);
    setOutput(frequencyHz, duty);

    if (durationMs > 0) {
        ToneParams* params = new ToneParams{this, durationMs};
        BaseType_t ret     = xTaskCreate(toneTask, "buz_tone", BUZZER_TASK_STACK, params,
                                         BUZZER_TASK_PRIORITY, &_task_handle);
        if (ret != pdPASS) {
            ESP_LOGE(TAG, "Failed to create tone task");
            setOutput(0, 0);
            delete params;
        }
    }

    xSemaphoreGive(_mutex);
}

/**
 * @brief Stop sound.
 */
void Buzzer::stop() {
    if (!_initialized)
        return;

    xSemaphoreTake(_mutex, portMAX_DELAY);
    killCurrentTask();
    xSemaphoreGive(_mutex);
}

/**
 * @brief Logarithmic frequency sweep.
 */
void Buzzer::sweepLog(uint32_t startHz, uint32_t endHz, uint32_t durationMs, uint8_t volume,
                      uint32_t stepMs) {
    if (!_initialized) {
        ESP_LOGE(TAG, "Not initialized - call init() first");
        return;
    }
    if (startHz == 0 || endHz == 0 || durationMs == 0 || stepMs == 0) {
        ESP_LOGE(TAG, "Sweep parameters cannot be zero");
        return;
    }

    SweepParams* params = new SweepParams{this, startHz, endHz, durationMs, volume, stepMs};

    xSemaphoreTake(_mutex, portMAX_DELAY);
    killCurrentTask();

    BaseType_t ret = xTaskCreate(sweepTask, "buz_sweep", BUZZER_TASK_STACK + 1024, params,
                                 BUZZER_TASK_PRIORITY, &_task_handle);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create sweep task");
        delete params;
    }

    xSemaphoreGive(_mutex);
}

/* ============================= Public API: Presets ============================= */

/**
 * @brief Quick beep.
 */
void Buzzer::beep() {
    tone(2000, 80, 50);
}

/**
 * @brief R2D2 chirp.
 */
void Buzzer::chirp() {
    static const BuzzerNote notes[] = {
            {400, 30, 55},  {800, 30, 55},  {1500, 30, 60}, {2500, 30, 65}, {4000, 40, 65},
            {5000, 50, 60}, /* Peak */
            {4000, 40, 60}, {2500, 30, 55}, {1500, 30, 55}, {800, 30, 50},  {400, 30, 45},
    };
    playMelody(notes, sizeof(notes) / sizeof(notes[0]), 0);
}

/**
 * @brief Two-tone alarm.
 */
void Buzzer::alarm() {
    static const BuzzerNote notes[] = {
            {900, 200, 70},  {1200, 200, 70}, {900, 200, 70},
            {1200, 200, 70}, {900, 200, 70},  {1200, 200, 70},
    };
    playMelody(notes, sizeof(notes) / sizeof(notes[0]), 0);
}

/**
 * @brief Success sound.
 */
void Buzzer::success() {
    static const BuzzerNote notes[] = {
            {523, 120, 55}, /* C5 */
            {659, 120, 55}, /* E5 */
            {784, 160, 60}, /* G5 (slightly longer for emphasis) */
    };
    playMelody(notes, sizeof(notes) / sizeof(notes[0]), 15);
}

/**
 * @brief Error sound.
 */
void Buzzer::error() {
    static const BuzzerNote notes[] = {
            {392, 150, 55}, /* G4  */
            {311, 150, 55}, /* Eb4 */
            {262, 200, 50}, /* C4  */
    };
    playMelody(notes, sizeof(notes) / sizeof(notes[0]), 15);
}

/**
 * @brief UI click.
 */
void Buzzer::click() {
    tone(6000, 15, 35);
}

/* ============================= Public API: Advanced ============================= */

/**
 * @brief Play a melody.
 */
bool Buzzer::playMelody(const BuzzerNote* notes, int count, uint16_t gapMs) {
    if (!_initialized) {
        ESP_LOGE(TAG, "Not initialized - call init() first");
        return false;
    }
    if (notes == NULL || count <= 0) {
        ESP_LOGE(TAG, "Invalid melody (null or empty)");
        return false;
    }

    /*
     * Copy notes to heap. The background task will free this when done.
     */
    BuzzerNote* notesCopy = new BuzzerNote[count];
    memcpy(notesCopy, notes, sizeof(BuzzerNote) * count);

    MelodyParams* params = new MelodyParams{this, notesCopy, count, gapMs};

    xSemaphoreTake(_mutex, portMAX_DELAY);
    killCurrentTask();

    BaseType_t ret = xTaskCreate(melodyTask, "buz_melody", BUZZER_TASK_STACK, params,
                                 BUZZER_TASK_PRIORITY, &_task_handle);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create melody task");
        delete[] notesCopy;
        delete params;
        xSemaphoreGive(_mutex);
        return false;
    }

    xSemaphoreGive(_mutex);
    /* cppcheck-suppress memleak
     * notesCopy and params are owned by the task from here on, and it
     * frees both before vTaskDelete. cppcheck cannot follow
     * ownership through xTaskCreate's void* parameter. */
    return true;
}

/**
 * @brief Check if buzzer is currently playing.
 */
bool Buzzer::isPlaying() const {
    return _task_handle != NULL;
}
