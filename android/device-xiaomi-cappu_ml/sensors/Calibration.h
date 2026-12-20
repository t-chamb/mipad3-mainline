/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Run-time calibration, which the CDD requires of a gyroscope and a magnetometer
 * (7.3.4 and 7.3.2: calibrated while in use, the parameters kept across reboots):
 *
 * - GyroCalibration estimates the gyroscope's zero-rate offset (bias) while the tablet
 *   lies still, which it tells from the variance of the gyroscope and the
 *   accelerometer.
 * - MagCalibration estimates the magnetometer's hard-iron offset, the field of the
 *   tablet's own magnets and magnetised parts, as the centre of the sphere that
 *   readings in many orientations lie on.
 *
 * The calibrated sensors report the reading less the bias, the uncalibrated ones the
 * reading and the bias (Sensor.h). CalibrationStore keeps both estimates in a file in
 * /data/vendor/sensors.
 */

#pragma once

#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <aidl/android/hardware/sensors/BnSensors.h>

#include "Source.h"

namespace aidl::android::hardware::sensors::cappu {

// The estimates on flash: one line per estimate, its key and its numbers. Saving is
// done by a thread of the store, so that a slow flash write never holds up the sensor
// thread that asked for it. The thread writes at most once in a few seconds, so a save
// may reach the file that much later; stop() writes what is still pending.
class CalibrationStore {
  public:
    explicit CalibrationStore(std::string path);
    // Calls stop().
    ~CalibrationStore();

    // The numbers saved under the key, if there are that many.
    std::optional<std::vector<float>> load(const std::string& key, size_t count) const;
    // Any thread.
    void save(const std::string& key, const std::vector<float>& values);
    // Writes what has been saved and is not in the file yet, and ends the writing
    // thread: what is saved after that stays in memory. For the end of the process;
    // one thread at a time.
    void stop();

  private:
    void writer();
    bool writeFile(const std::map<std::string, std::vector<float>>& values) const;

    const std::string mPath;
    std::thread mThread;  // the writer; started by the constructor, joined by stop()

    mutable std::mutex mMutex;  // guards everything below
    std::condition_variable mWakeUp;
    std::map<std::string, std::vector<float>> mValues;
    bool mDirty = false;
    bool mStop = false;
};

// What the calibrated and the uncalibrated sensors take from an estimator.
class Calibration {
  public:
    virtual ~Calibration() = default;
    // The bias in the device frame and Android's units, and how far to trust it.
    virtual void get(Vec3* bias, SensorStatus* status) const = 0;
};

// Calls a function for every sample of a source: the way an estimator listens to more
// than one source.
class SampleInput : public SampleListener {
  public:
    explicit SampleInput(std::function<void(const Sample&)> function)
        : mFunction(std::move(function)) {}
    void onSample(const Sample& sample) override { mFunction(sample); }

  private:
    const std::function<void(const Sample&)> mFunction;
};

// Mean and variance of each axis over a run of samples.
class AxisStatistics {
  public:
    void add(const Vec3& values);
    void add(const AxisStatistics& other);
    void reset() { *this = AxisStatistics(); }
    size_t count() const { return mCount; }
    Vec3 mean() const;
    double maxVariance() const;  // the largest of the three

  private:
    size_t mCount = 0;
    std::array<double, 3> mSum{};
    std::array<double, 3> mSumOfSquares{};
};

class GyroCalibration : public Calibration {
  public:
    // useAccelerometer: whether accelerometer samples come in (accelerometerInput());
    // without, stillness is told from the gyroscope alone.
    GyroCalibration(CalibrationStore* store, bool useAccelerometer);

    void get(Vec3* bias, SensorStatus* status) const override;

    // Feed these with every gyroscope sample and with accelerometer samples while the
    // gyroscope runs.
    SampleListener* gyroscopeInput() { return &mGyroscopeInput; }
    SampleListener* accelerometerInput() { return &mAccelerometerInput; }

  private:
    void addGyroscope(const Sample& sample);
    void addAccelerometer(const Sample& sample);
    void resetLocked();
    void updateLocked(const Vec3& estimate);

    CalibrationStore* const mStore;
    const bool mUseAccelerometer;
    SampleInput mGyroscopeInput;
    SampleInput mAccelerometerInput;

    mutable std::mutex mMutex;  // guards everything below
    Vec3 mBias{};
    SensorStatus mStatus;
    bool mEstimatedThisRun = false;
    Vec3 mSavedBias{};
    int64_t mLastSampleNs = 0;
    int64_t mWindowStartNs = 0;
    AxisStatistics mWindow;               // gyroscope, the window being collected
    AxisStatistics mAccelerometerWindow;  // accelerometer, the same window
    int64_t mStillStartNs = 0;
    AxisStatistics mStill;  // gyroscope, the still windows in a row so far
    Vec3 mStillGravity{};   // accelerometer mean of the first of them
};

class MagCalibration : public Calibration {
  public:
    explicit MagCalibration(CalibrationStore* store);

    void get(Vec3* bias, SensorStatus* status) const override;

    // Feed this with every magnetometer sample.
    SampleListener* input() { return &mInput; }

  private:
    void add(const Sample& sample);
    void fitLocked();

    CalibrationStore* const mStore;
    SampleInput mInput;

    mutable std::mutex mMutex;  // guards everything below
    Vec3 mOffset{};
    SensorStatus mStatus;
    Vec3 mSavedOffset{};
    std::vector<Vec3> mPoints;  // readings far enough apart, oldest replaced first
    size_t mOldest = 0;
    size_t mNewPoints = 0;  // since the last fit
};

}  // namespace aidl::android::hardware::sensors::cappu
