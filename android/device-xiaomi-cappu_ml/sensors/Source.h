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
 * The hardware data streams: one per IIO channel type that a sensor of Android is made
 * of (the BMI160's accelerometer and gyroscope, the magnetometer, the light sensor).
 * Each is polled through sysfs by a thread of its own, at the rate its fastest
 * listener asks for, and each sample goes to every listener that is due for one. The
 * listeners are the sensors of Android (Sensor.h) and the calibration estimators
 * (Calibration.h), so a calibrated and an uncalibrated sensor of the same hardware,
 * and the estimator behind them, all see the same samples while the hardware is read
 * only once.
 */

#pragma once

#include <array>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Iio.h"

namespace aidl::android::hardware::sensors::cappu {

using Vec3 = std::array<float, 3>;

struct Sample {
    int64_t timestampNs;  // CLOCK_BOOTTIME, the middle of the read
    Vec3 values;          // Android's units and device frame; a scalar is values[0]
};

class SampleListener {
  public:
    virtual ~SampleListener() = default;
    // Called on the source's thread, which holds none of its locks then.
    virtual void onSample(const Sample& sample) = 0;
};

class Source {
  public:
    virtual ~Source() = default;

    const std::string& name() const { return mName; }
    // The fastest and slowest polling the source offers, in microseconds.
    int32_t minDelayUs() const { return mMinDelayUs; }
    int32_t maxDelayUs() const { return mMaxDelayUs; }
    // Largest magnitude a sample can have, and the step between two values.
    float maxRange() const { return mMaxRange; }
    float resolution() const { return mResolution; }

    // The listener gets a sample every periodNs (no more often; the period is brought
    // into minDelayUs..maxDelayUs), starting with the next one read. A listener that
    // is subscribed already changes its period.
    void subscribe(SampleListener* listener, int64_t periodNs);
    // The listener gets every sample the source reads for its other listeners but does
    // not make it read any: it adds nothing to the cost of the hardware.
    void follow(SampleListener* listener);
    // No sample read after this returns goes to the listener; one that the source's
    // thread is handing out already may still reach it. A listener must therefore
    // outlive the source, and one that must not report such a sample has to tell by
    // itself (Sensor::onSample).
    void unsubscribe(SampleListener* listener);

  protected:
    explicit Source(std::string name) : mName(std::move(name)) {}

    // Starts the polling thread; the subclass calls it once everything read() uses is
    // set up. stop() must be called from the subclass's destructor, before that is
    // gone.
    void start();
    void stop();

    // One sample's values; false if the hardware could not be read.
    virtual bool read(Vec3* values) = 0;
    // Lets the hardware run at a rate that serves polling at this period.
    virtual void setHardwarePeriod(int64_t /* periodNs */) {}

    const std::string mName;
    int32_t mMinDelayUs = 0;
    int32_t mMaxDelayUs = 0;
    float mMaxRange = 0;
    float mResolution = 0;

  private:
    struct Subscription {
        bool follower;
        int64_t periodNs;  // followers: 0
        int64_t nextNs;    // a sample from about this time on is due; 0: the next one
    };

    void run();
    // Polling period for the listeners as they are now, 0 if nothing needs reading.
    // Called with mMutex held.
    void updatePeriodLocked();

    std::mutex mMutex;  // guards everything below
    std::condition_variable mWakeUp;
    std::map<SampleListener*, Subscription> mListeners;
    int64_t mPeriodNs = 0;
    int64_t mNextReadNs = 0;
    int64_t mLastReadNs = 0;
    bool mStop = false;
    std::thread mThread;
};

// What the board has: which IIO device and channel type serves a vector source and
// what Android requires of it.
struct VectorSourceSpec {
    std::string name;                // for the log
    std::vector<std::string> chips;  // IIO device names or names of their I2C clients
    std::string channelType;         // IIO channel type: accel, anglvel, magn
    double toAndroid;                // IIO unit to Android's (m/s^2, rad/s, uT)
    double minRange;                 // Android units: the finest scale that covers it is set
    int32_t minDelayFloorUs;         // fastest this HAL polls the chip through sysfs
    double minHardwareRateHz;        // slowest output data rate the chip may be set to
};

// <in_type>_{x,y,z}_raw read as (raw + offset) * scale and turned into the device frame
// by the IIO mount matrix
class IioVectorSource : public Source {
  public:
    static std::unique_ptr<IioVectorSource> create(const VectorSourceSpec& spec);
    ~IioVectorSource() override { stop(); }

  protected:
    bool read(Vec3* values) override;
    void setHardwarePeriod(int64_t periodNs) override;

  private:
    IioVectorSource(const VectorSourceSpec& spec, IioDevice device);
    bool init();

    const VectorSourceSpec mSpec;
    const IioDevice mDevice;
    std::string mPrefix;  // "in_accel"
    std::array<SysfsValue, 3> mRaw;
    std::array<double, 3> mScale{};   // per axis, IIO unit per count, times toAndroid
    std::array<double, 3> mOffset{};  // per axis, counts
    MountMatrix mMatrix{};
    std::optional<std::string> mFrequencyAttr;
    std::vector<AvailableValue> mFrequencies;  // only those the chip may be set to
    std::string mFrequencySet;
};

struct LightSourceSpec {
    std::string name;
    std::vector<std::string> chips;
    std::string calibscale;  // written to in_illuminance_calibscale; empty: left alone
    float maxRange;          // lux
    float resolution;        // lux
    int32_t minDelayFloorUs;
};

// ambient light: in_illuminance_input (lux), or raw with scale and offset
class IioLightSource : public Source {
  public:
    static std::unique_ptr<IioLightSource> create(const LightSourceSpec& spec);
    ~IioLightSource() override { stop(); }

  protected:
    bool read(Vec3* values) override;

  private:
    IioLightSource(const LightSourceSpec& spec, IioDevice device);
    bool init();

    const LightSourceSpec mSpec;
    const IioDevice mDevice;
    SysfsValue mValue;
    double mScale = 1;
    double mOffset = 0;
};

}  // namespace aidl::android::hardware::sensors::cappu
