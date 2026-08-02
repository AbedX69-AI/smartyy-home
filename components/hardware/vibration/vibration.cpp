/**
 * @file vibration.cpp
 * @brief Vibration motor driver implementation (ESP-IDF).
 *
 * @details
 * Implements PWM-based vibration control using LEDC peripheral.
 * All timed vibrations use background FreeRTOS tasks for non-blocking playback.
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
 * This driver is structurally almost identical to the buzzer driver,
 * but SIMPLER because vibration motors don't care about frequency:
 * 
 *     BUZZER:     frequency (pitch) + duty (volume)
 *     VIBRATION:  fixed frequency   + duty (intensity)
 * 
 * The PWM frequency is locked at 5kHz. We only change the duty cycle
 * to control how strong the vibration feels.
 * 
 * =============================================================================
 * WHY 5kHz PWM FREQUENCY?
 * =============================================================================
 * 
 * The motor doesn't care what frequency we use. But WE care because:
 * 
 *     TOO LOW (< 1kHz):
 *         Motor makes audible whining/buzzing noise
 *         The ON/OFF switching is slow enough for you to hear it
 *     
 *     JUST RIGHT (5kHz):
 *         Above human hearing threshold for most people
 *         Motor runs smoothly, no audible whine
 *         Low enough that the MOSFET/transistor switches efficiently
 *     
 *     TOO HIGH (> 20kHz):
 *         Works fine but wastes switching energy
 *         No benefit since motor inertia smooths everything anyway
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
 */

#include "vibration.h"
#include <esp_log.h>
#include <string.h>

static const char* TAG = "Vibration";

/*
 * =============================================================================
 * LEDC HARDWARE CONFIGURATION
 * =============================================================================
 * 
 * Uses Timer 1 and Channel 1 to avoid conflict with buzzer (Timer 0, Channel 0).
 */

#define VIB_LEDC_MODE       LEDC_LOW_SPEED_MODE
#define VIB_LEDC_TIMER      LEDC_TIMER_1    // Different from buzzer!
#define VIB_LEDC_CHANNEL    LEDC_CHANNEL_1  // Different from buzzer!
#define VIB_DUTY_RESOLUTION LEDC_TIMER_10_BIT
#define VIB_MAX_DUTY        1023
#define VIB_PWM_FREQ_HZ     5000  // 5kHz - above audible range

#define VIB_TASK_STACK    2048
#define VIB_TASK_PRIORITY 5

// Timeout for waiting for task to stop gracefully (in ms)
#define VIB_STOP_TIMEOUT_MS 100

/*
 * =============================================================================
 * INTERNAL STRUCTS
 * =============================================================================
 */

struct VibrateParams {
    Vibration* self;
    uint32_t durationMs;
};

struct PatternParams {
    Vibration* self;
    VibrationStep* steps;
    int count;
};

/* ============================= Constructor / Destructor ============================= */

/**
 * @brief Construct a Vibration instance.
 */
Vibration::Vibration(gpio_num_t pin)
    : _pin(pin), _initialized(false), _task_handle(NULL), _mutex(NULL), _stop_requested(false) {
    // Nothing else - init() sets up hardware
}

/**
 * @brief Destructor.
 */
Vibration::~Vibration() {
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
bool Vibration::init() {
    ESP_LOGI(TAG, "Initializing vibration motor on GPIO %d", pin);

    /*
     * Create mutex for thread-safe access.
     */
    _mutex = xSemaphoreCreateMutex();
    if (_mutex == NULL) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return false;
    }

    /*
     * Configure LEDC timer at 5kHz (above audible range).
     */
    ledc_timer_config_t timerCfg = {};
    timerCfg.speed_mode          = VIB_LEDC_MODE;
    timerCfg.timer_num           = VIB_LEDC_TIMER;
    timerCfg.duty_resolution     = VIB_DUTY_RESOLUTION;
    timerCfg.freq_hz             = VIB_PWM_FREQ_HZ;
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
     * duty = 0 means motor is off initially.
     */
    ledc_channel_config_t channelCfg = {};
    channelCfg.speed_mode            = VIB_LEDC_MODE;
    channelCfg.channel               = VIB_LEDC_CHANNEL;
    channelCfg.timer_sel             = VIB_LEDC_TIMER;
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
    ESP_LOGI(TAG, "Vibration motor initialized on GPIO %d", pin);
    return true;
}

/* ============================= Internal Helpers ============================= */

/**
 * @brief Convert intensity percentage to LEDC duty value.
 */
uint32_t Vibration::intensityToDuty(uint8_t intensity) {
    if (intensity == 0)
        return 0;
    if (intensity > 100)
        intensity = 100;
    // Linear mapping for motors (unlike buzzer which maxes at 50%)
    return (uint32_t)intensity * VIB_MAX_DUTY / 100;
}

/**
 * @brief Set LEDC duty.
 */
void Vibration::setOutput(uint32_t duty) {
    ledc_set_duty(VIB_LEDC_MODE, VIB_LEDC_CHANNEL, duty);
    ledc_update_duty(VIB_LEDC_MODE, VIB_LEDC_CHANNEL);
}

/**
 * @brief Gracefully stop current background task and stop motor.
 * 
 * @note MUST be called while holding the mutex.
 */
void Vibration::killCurrentTask() {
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
        while (_task_handle != NULL && waited < VIB_STOP_TIMEOUT_MS) {
            vTaskDelay(pdMS_TO_TICKS(5));
            waited += 5;
        }

        // Re-acquire mutex
        xSemaphoreTake(_mutex, portMAX_DELAY);

        // If task still running after timeout, force-delete it
        if (_task_handle != NULL) {
            ESP_LOGW(TAG, "Task didn't exit gracefully, forcing delete");
            vTaskDelete(_task_handle);
            _task_handle = NULL;
        }

        _stop_requested = false;
    }

    // Ensure motor is stopped
    setOutput(0);
}

/* ============================= Background Tasks ============================= */

/**
 * @brief Vibrate task: runs motor for duration then stops.
 */
void Vibration::vibrateTask(void* pvParameters) {
    VibrateParams* params = (VibrateParams*)pvParameters;
    Vibration* self       = params->self;
    uint32_t durationMs   = params->durationMs;
    delete params;

    /*
     * Sleep in small increments and check stopRequested between each.
     * This allows quick cancellation without waiting for the full duration.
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

    // Clean exit: stop motor and clear handle
    xSemaphoreTake(self->mutex, portMAX_DELAY);
    self->setOutput(0);
    self->_task_handle = NULL;
    xSemaphoreGive(self->mutex);

    vTaskDelete(NULL);
}

/**
 * @brief Pattern task: plays a sequence of vibration steps.
 */
void Vibration::patternTask(void* pvParameters) {
    PatternParams* params = (PatternParams*)pvParameters;
    Vibration* self       = params->self;

    for (int i = 0; i < params->count && !self->stop_requested; i++) {
        VibrationStep* step = &params->steps[i];

        if (step->intensity == 0) {
            self->setOutput(0);
        } else {
            uint32_t duty = self->intensityToDuty(step->intensity);
            self->setOutput(duty);
        }

        // Sleep in small increments to allow quick cancellation
        uint32_t elapsed = 0;
        while (elapsed < step->durationMs && !self->stop_requested) {
            uint32_t sleepTime = 20;
            if (elapsed + sleepTime > step->durationMs) {
                sleepTime = step->durationMs - elapsed;
            }
            vTaskDelay(pdMS_TO_TICKS(sleepTime));
            elapsed += sleepTime;
        }
    }

    delete[] params->steps;
    delete params;

    xSemaphoreTake(self->mutex, portMAX_DELAY);
    self->setOutput(0);
    self->_task_handle = NULL;
    xSemaphoreGive(self->mutex);

    vTaskDelete(NULL);
}

/* ============================= Public API: Core ============================= */

/**
 * @brief Vibrate for a duration.
 */
void Vibration::vibrate(uint32_t durationMs, uint8_t intensity) {
    if (!_initialized) {
        ESP_LOGE(TAG, "Not initialized - call init() first");
        return;
    }

    xSemaphoreTake(_mutex, portMAX_DELAY);
    killCurrentTask();

    if (intensity == 0) {
        xSemaphoreGive(_mutex);
        return;
    }

    uint32_t duty = intensityToDuty(intensity);
    setOutput(duty);

    if (durationMs > 0) {
        VibrateParams* params = new VibrateParams{this, durationMs};
        BaseType_t ret        = xTaskCreate(vibrateTask, "vib_pulse", VIB_TASK_STACK, params,
                                            VIB_TASK_PRIORITY, &_task_handle);
        if (ret != pdPASS) {
            ESP_LOGE(TAG, "Failed to create vibrate task");
            setOutput(0);
            delete params;
        }
    }

    xSemaphoreGive(_mutex);
}

/**
 * @brief Stop vibration.
 */
void Vibration::stop() {
    if (!_initialized)
        return;

    xSemaphoreTake(_mutex, portMAX_DELAY);
    killCurrentTask();
    xSemaphoreGive(_mutex);
}

/* ============================= Public API: Presets ============================= */

/**
 * @brief Quick notification tap.
 */
void Vibration::tap() {
    vibrate(150, 100);
}

/**
 * @brief Double tap.
 */
void Vibration::doubleTap() {
    static const VibrationStep steps[] = {
            {150, 100},  // First tap
            {150, 0},    // Gap (motor needs time to actually stop)
            {150, 100},  // Second tap
    };
    playPattern(steps, sizeof(steps) / sizeof(steps[0]));
}

/**
 * @brief Triple tap.
 */
void Vibration::tripleTap() {
    static const VibrationStep steps[] = {
            {150, 100},  // First tap
            {150, 0},    // Gap
            {150, 100},  // Second tap
            {150, 0},    // Gap
            {150, 100},  // Third tap
    };
    playPattern(steps, sizeof(steps) / sizeof(steps[0]));
}

/**
 * @brief Heartbeat pattern.
 */
void Vibration::heartbeat() {
    static const VibrationStep steps[] = {
            {120, 80},   // "ba" - lighter first beat
            {150, 0},    // Pause (motor must fully stop here)
            {250, 100},  // "BUM" - stronger, longer second beat
    };
    playPattern(steps, sizeof(steps) / sizeof(steps[0]));
}

/**
 * @brief Alarm buzz.
 */
void Vibration::alarm() {
    static const VibrationStep steps[] = {
            {400, 100},  // Buzz
            {250, 0},    // Gap
            {400, 100},  // Buzz
            {250, 0},    // Gap
            {400, 100},  // Buzz
            {250, 0},    // Gap
            {400, 100},  // Buzz
    };
    playPattern(steps, sizeof(steps) / sizeof(steps[0]));
}

/**
 * @brief Gentle ramp-up pulse.
 */
void Vibration::pulse() {
    static const VibrationStep steps[] = {
            {150, 40},   // Gentle start (above motor threshold)
            {150, 60},   // Building
            {150, 80},   // Getting there
            {150, 100},  // Peak
            {150, 60},   // Fade down
    };
    playPattern(steps, sizeof(steps) / sizeof(steps[0]));
}

/* ============================= Public API: Advanced ============================= */

/**
 * @brief Play a custom pattern.
 */
bool Vibration::playPattern(const VibrationStep* steps, int count) {
    if (!_initialized) {
        ESP_LOGE(TAG, "Not initialized - call init() first");
        return false;
    }
    if (steps == NULL || count <= 0) {
        ESP_LOGE(TAG, "Invalid pattern (null or empty)");
        return false;
    }

    VibrationStep* stepsCopy = new VibrationStep[count];
    memcpy(stepsCopy, steps, sizeof(VibrationStep) * count);

    PatternParams* params = new PatternParams{this, stepsCopy, count};

    xSemaphoreTake(_mutex, portMAX_DELAY);
    killCurrentTask();

    BaseType_t ret = xTaskCreate(patternTask, "vib_pattern", VIB_TASK_STACK, params,
                                 VIB_TASK_PRIORITY, &_task_handle);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create pattern task");
        delete[] stepsCopy;
        delete params;
        xSemaphoreGive(_mutex);
        return false;
    }

    xSemaphoreGive(_mutex);
    /* cppcheck-suppress memleak
     * stepsCopy and params are owned by the task from here on, and it
     * frees both before vTaskDelete. cppcheck cannot follow
     * ownership through xTaskCreate's void* parameter. */
    return true;
}

/**
 * @brief Check if vibration is currently active.
 */
bool Vibration::isVibrating() const {
    return _task_handle != NULL;
}
