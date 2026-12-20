/*
 * Copyright (C) 2021 The Android Open Source Project
 * Changes for the Xiaomi Mi Pad 3 (cappu), 2026.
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

#define LOG_TAG "sensors-cappu"

#include "Sensors.h"

#include <math.h>

#include <algorithm>

#include <hardware_legacy/power.h>
#include <log/log.h>
#include <utils/SystemClock.h>

using ::ndk::ScopedAStatus;

namespace aidl::android::hardware::sensors::cappu {

namespace {

/*
 * The sensors on the board's i2c4 (i2c@11011000), see mt8176-xiaomi-cappu.dts. The
 * mount matrices that turn the chips' axes into Android's frame are in the device tree;
 * the sources apply what the drivers report in in_*_mount_matrix.
 *
 * The polling floors are what this HAL reads through sysfs, one I2C transfer per axis
 * (about 0.25 ms each on the tablet): 200 Hz for the BMI160; 20 Hz for the
 * magnetometer, whose driver starts a single measurement for every axis it is asked
 * for and waits for it in steps of up to 10 ms (about 12 ms per axis on the tablet).
 *
 * The chip at 0x68 answers with the chip ID 0xd3, which the mainline driver takes for a
 * BMI120 and Bosch's own driver of the stock kernel for a BMI160 ("C3"); the device
 * tree calls it a BMI160, and its I2C client may be either.
 */
const VectorSourceSpec kAccelerometerSource = {
        .name = "accelerometer",
        .chips = {"bmi160", "bmi120"},
        .channelType = "accel",
        .toAndroid = 1.0,  // m/s^2
        // 4 g (CDD 7.3.1), less the rounding of the driver's scale: its 4 g setting,
        // 0.001197 m/s^2 per count, reaches 39.22 m/s^2 (CTS: 4 * 9.80)
        .minRange = 4 * 9.80,
        .minDelayFloorUs = 5000,
        // below 12.5 Hz only with undersampling, which the driver does not set
        .minHardwareRateHz = 12.5,
};

const VectorSourceSpec kGyroscopeSource = {
        .name = "gyroscope",
        .chips = {"bmi160", "bmi120"},
        .channelType = "anglvel",
        .toAndroid = 1.0,                 // rad/s
        .minRange = 1000.0 * M_PI / 180,  // 1000 degrees per second (CDD 7.3.4)
        .minDelayFloorUs = 5000,
        .minHardwareRateHz = 0,  // the driver offers 25 Hz and up, all of them valid
};

/*
 * The magnetometer answers with the device ID of an AK09916 (WIA2 0x09), although the
 * stock kernel calls it an AK09912: the device tree says ak09916, so its I2C client is
 * "ak09916". The ak8975 driver names the IIO device after the bus address when it comes
 * from the device tree; the HAL finds it by its I2C client.
 */
const VectorSourceSpec kMagnetometerSource = {
        .name = "magnetometer",
        .chips = {"ak09916", "ak09912"},
        .channelType = "magn",
        .toAndroid = 100.0,  // gauss to microtesla
        .minRange = 0,       // one range only
        .minDelayFloorUs = 50000,
        .minHardwareRateHz = 0,
};

/*
 * The CM3232 sits behind a window that passes about 6 % of the light. The stock driver
 * multiplies by 17 for it (GLASS_FACTOR in alsps/cm3232-new/cm3232.c: lux = 17 * counts
 * * 0.032), and the stock auto-brightness curve is in those units. Here the factor goes
 * into the driver's calibration scale (1.0 is 100000, CM3232_CALIBSCALE_RESOLUTION), so
 * the driver multiplies before it rounds to whole lux. At its integration time of 200 ms
 * the counts run out at 65535 * 0.032 * 17 = 35651 lux.
 */
const LightSourceSpec kLightSource = {
        .name = "light",
        .chips = {"cm3232"},
        .calibscale = "1700000",
        .maxRange = 35651.0f,
        .resolution = 1.0f,
        .minDelayFloorUs = 100000,
};

// Fixed handles: the list must stay the same across restarts of the HAL (ISensors.aidl,
// getSensorsList), whichever sensors it finds.
enum Handle : int32_t {
    kAccelerometerHandle = 1,
    kGyroscopeHandle,
    kGyroscopeUncalibratedHandle,
    kMagneticFieldHandle,
    kMagneticFieldUncalibratedHandle,
    kLightHandle,
};

// Currents are the datasheets' typical figures in normal mode (the magnetometer's at
// 100 measurements a second).
const SensorSpec kAccelerometer = {kAccelerometerHandle, SensorType::ACCELEROMETER,
                                   "BMI160 Accelerometer", "Bosch Sensortec", 0.18f};
const SensorSpec kGyroscope = {kGyroscopeHandle, SensorType::GYROSCOPE, "BMI160 Gyroscope",
                               "Bosch Sensortec", 0.85f};
const SensorSpec kGyroscopeUncalibrated = {
        kGyroscopeUncalibratedHandle, SensorType::GYROSCOPE_UNCALIBRATED,
        "BMI160 Gyroscope Uncalibrated", "Bosch Sensortec", 0.85f};
const SensorSpec kMagneticField = {kMagneticFieldHandle, SensorType::MAGNETIC_FIELD,
                                   "AK09916 Magnetometer", "Asahi Kasei Microdevices", 1.1f};
const SensorSpec kMagneticFieldUncalibrated = {
        kMagneticFieldUncalibratedHandle, SensorType::MAGNETIC_FIELD_UNCALIBRATED,
        "AK09916 Magnetometer Uncalibrated", "Asahi Kasei Microdevices", 1.1f};
const SensorSpec kLight = {kLightHandle, SensorType::LIGHT, "CM3232 Light Sensor",
                           "Capella Microsystems", 0.11f};

// The gyroscope's estimator tells stillness from the accelerometer too: while a
// gyroscope sensor runs, the accelerometer is read at the same period, but at most
// 50 and at least 5 times a second.
constexpr int64_t kMinStillnessAccelerometerPeriodNs = 20 * 1000 * 1000;
constexpr int64_t kMaxStillnessAccelerometerPeriodNs = 200 * 1000 * 1000;

// Owned by system, created by the rc file of the service.
constexpr char kCalibrationFile[] = "/data/vendor/sensors/calibration";

}  // namespace

Sensors::Sensors() {
    mCalibrationStore = std::make_unique<CalibrationStore>(kCalibrationFile);

    mAccelerometerSource = IioVectorSource::create(kAccelerometerSource);
    mGyroscopeSource = IioVectorSource::create(kGyroscopeSource);
    mMagnetometerSource = IioVectorSource::create(kMagnetometerSource);
    mLightSource = IioLightSource::create(kLightSource);

    if (mAccelerometerSource) {
        addSensor(std::make_unique<VectorSensor>(kAccelerometer, mAccelerometerSource.get(),
                                                 nullptr, this));
    }
    if (mGyroscopeSource) {
        mGyroCalibration = std::make_unique<GyroCalibration>(mCalibrationStore.get(),
                                                             mAccelerometerSource != nullptr);
        mGyroscope = addSensor(std::make_unique<VectorSensor>(kGyroscope, mGyroscopeSource.get(),
                                                              mGyroCalibration.get(), this));
        mGyroscopeUncalibrated = addSensor(std::make_unique<UncalibratedSensor>(
                kGyroscopeUncalibrated, mGyroscopeSource.get(), mGyroCalibration.get(), this));
    }
    if (mMagnetometerSource) {
        mMagCalibration = std::make_unique<MagCalibration>(mCalibrationStore.get());
        mMagneticField = addSensor(std::make_unique<VectorSensor>(
                kMagneticField, mMagnetometerSource.get(), mMagCalibration.get(), this));
        mMagneticFieldUncalibrated = addSensor(std::make_unique<UncalibratedSensor>(
                kMagneticFieldUncalibrated, mMagnetometerSource.get(), mMagCalibration.get(),
                this));
    }
    if (mLightSource) {
        addSensor(std::make_unique<LightSensor>(kLight, mLightSource.get(), this));
    }
    ALOGI("%zu sensors", mSensors.size());
}

Sensors::~Sensors() {
    // the sources first: no thread calls into anything below once they are gone
    mAccelerometerSource.reset();
    mGyroscopeSource.reset();
    mMagnetometerSource.reset();
    mLightSource.reset();
    {
        std::lock_guard<std::mutex> lock(mWriteLock);
        deleteEventFlagLocked();
    }
    mReadWakeLockQueueRun = false;
    if (mWakeLockThread.joinable()) mWakeLockThread.join();
}

Sensor* Sensors::addSensor(std::unique_ptr<Sensor> sensor) {
    Sensor* raw = sensor.get();
    mSensors[sensor->getSensorInfo().sensorHandle] = std::move(sensor);
    return raw;
}

Sensor* Sensors::findSensor(int32_t handle) const {
    auto it = mSensors.find(handle);
    return it == mSensors.end() ? nullptr : it->second.get();
}

void Sensors::writeCalibration() {
    mCalibrationStore->stop();
}

void Sensors::updateCalibrationInputs() {
    std::lock_guard<std::mutex> lock(mCalibrationInputsLock);

    if (mGyroCalibration) {
        int64_t fastestNs = 0;
        for (const Sensor* sensor : {mGyroscope, mGyroscopeUncalibrated}) {
            int64_t periodNs = sensor->activePeriodNs();
            if (periodNs != 0)
                fastestNs = fastestNs == 0 ? periodNs : std::min(fastestNs, periodNs);
        }
        if (fastestNs != 0) {
            // every gyroscope sample the sensors get, and accelerometer samples beside
            mGyroscopeSource->follow(mGyroCalibration->gyroscopeInput());
            if (mAccelerometerSource) {
                mAccelerometerSource->subscribe(
                        mGyroCalibration->accelerometerInput(),
                        std::clamp(fastestNs, kMinStillnessAccelerometerPeriodNs,
                                   kMaxStillnessAccelerometerPeriodNs));
            }
        } else {
            mGyroscopeSource->unsubscribe(mGyroCalibration->gyroscopeInput());
            if (mAccelerometerSource) {
                mAccelerometerSource->unsubscribe(mGyroCalibration->accelerometerInput());
            }
        }
    }

    if (mMagCalibration) {
        if (mMagneticField->activePeriodNs() != 0 ||
            mMagneticFieldUncalibrated->activePeriodNs() != 0) {
            mMagnetometerSource->follow(mMagCalibration->input());
        } else {
            mMagnetometerSource->unsubscribe(mMagCalibration->input());
        }
    }
}

ScopedAStatus Sensors::activate(int32_t in_sensorHandle, bool in_enabled) {
    Sensor* sensor = findSensor(in_sensorHandle);
    if (!sensor) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    sensor->activate(in_enabled);
    updateCalibrationInputs();
    return ScopedAStatus::ok();
}

ScopedAStatus Sensors::batch(int32_t in_sensorHandle, int64_t in_samplingPeriodNs,
                             int64_t /* in_maxReportLatencyNs: nothing is batched */) {
    Sensor* sensor = findSensor(in_sensorHandle);
    if (!sensor) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    sensor->batch(in_samplingPeriodNs);
    updateCalibrationInputs();
    return ScopedAStatus::ok();
}

ScopedAStatus Sensors::configDirectReport(int32_t /* in_sensorHandle */,
                                          int32_t /* in_channelHandle */,
                                          ISensors::RateLevel /* in_rate */,
                                          int32_t* _aidl_return) {
    *_aidl_return = EX_UNSUPPORTED_OPERATION;
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Sensors::flush(int32_t in_sensorHandle) {
    Sensor* sensor = findSensor(in_sensorHandle);
    if (!sensor) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    return sensor->flush();
}

ScopedAStatus Sensors::getSensorsList(std::vector<SensorInfo>* _aidl_return) {
    for (const auto& sensor : mSensors) _aidl_return->push_back(sensor.second->getSensorInfo());
    return ScopedAStatus::ok();
}

ScopedAStatus Sensors::initialize(
        const MQDescriptor<Event, SynchronizedReadWrite>& in_eventQueueDescriptor,
        const MQDescriptor<int32_t, SynchronizedReadWrite>& in_wakeLockDescriptor,
        const std::shared_ptr<ISensorsCallback>& in_sensorsCallback) {
    ALOGI("initializing");
    ScopedAStatus result = ScopedAStatus::ok();

    // the framework starts from scratch: every sensor off
    for (const auto& sensor : mSensors) sensor.second->activate(false);
    updateCalibrationInputs();

    if (mReadWakeLockQueueRun.load()) {
        mReadWakeLockQueueRun = false;
        mWakeLockThread.join();
    }

    mCallback = in_sensorsCallback;

    {
        std::lock_guard<std::mutex> lock(mWriteLock);

        mEventQueue = std::make_unique<AidlMessageQueue<Event, SynchronizedReadWrite>>(
                in_eventQueueDescriptor, true /* resetPointers */);

        deleteEventFlagLocked();
        // tells the framework that events have been written to the Event FMQ
        if (EventFlag::createEventFlag(mEventQueue->getEventFlagWord(), &mEventQueueFlag) !=
            ::android::OK) {
            result = ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }

        mWakeLockQueue = std::make_unique<AidlMessageQueue<int32_t, SynchronizedReadWrite>>(
                in_wakeLockDescriptor, true /* resetPointers */);

        if (!mCallback || !mEventQueue->isValid() || !mWakeLockQueue->isValid() ||
            mEventQueueFlag == nullptr) {
            result = ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
    }

    mReadWakeLockQueueRun = true;
    mWakeLockThread = std::thread(&Sensors::readWakeLockFMQ, this);
    return result;
}

ScopedAStatus Sensors::injectSensorData(const Event& in_event) {
    // Operation environment data, which these sensors have no use for.
    if (in_event.sensorType == SensorType::ADDITIONAL_INFO) return ScopedAStatus::ok();
    // Data injection is not supported (see setOperationMode).
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Sensors::registerDirectChannel(const ISensors::SharedMemInfo& /* in_mem */,
                                             int32_t* _aidl_return) {
    *_aidl_return = EX_UNSUPPORTED_OPERATION;
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Sensors::setOperationMode(ISensors::OperationMode in_mode) {
    if (in_mode == ISensors::OperationMode::NORMAL) return ScopedAStatus::ok();
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus Sensors::unregisterDirectChannel(int32_t /* in_channelHandle */) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

void Sensors::postEvents(const std::vector<Event>& events, bool wakeup) {
    std::lock_guard<std::mutex> lock(mWriteLock);
    if (mEventQueue == nullptr || events.empty()) return;
    if (!mEventQueue->write(events.data(), events.size())) {
        ALOGW("event queue full, %zu events dropped", events.size());
        return;
    }
    // Without the flag the reader cannot be woken, and a wake lock taken for it would
    // be held for nothing.
    if (mEventQueueFlag == nullptr) return;
    mEventQueueFlag->wake(static_cast<uint32_t>(BnSensors::EVENT_QUEUE_FLAG_BITS_READ_AND_PROCESS));
    // held until the framework has taken a wake lock of its own for the WAKE_UP events
    if (wakeup) updateWakeLock(static_cast<int32_t>(events.size()), 0);
}

void Sensors::deleteEventFlagLocked() {
    if (mEventQueueFlag != nullptr) {
        ::android::status_t status = EventFlag::deleteEventFlag(&mEventQueueFlag);
        if (status != ::android::OK) ALOGI("cannot delete the event flag: %d", status);
    }
}

void Sensors::readWakeLockFMQ() {
    while (mReadWakeLockQueueRun.load()) {
        constexpr int64_t kReadTimeoutNs = 500 * 1000 * 1000;  // 500 ms
        int32_t eventsHandled = 0;
        // With a timeout, so that a wake lock held for too long is let go anyway.
        mWakeLockQueue->readBlocking(&eventsHandled, 1 /* count */, 0 /* readNotification */,
                                     static_cast<uint32_t>(WAKE_LOCK_QUEUE_FLAG_BITS_DATA_WRITTEN),
                                     kReadTimeoutNs);
        updateWakeLock(0, eventsHandled);
    }
}

void Sensors::updateWakeLock(int32_t eventsWritten, int32_t eventsHandled) {
    std::lock_guard<std::mutex> lock(mWakeLockLock);
    int64_t outstanding =
            static_cast<int64_t>(mOutstandingWakeUpEvents) + eventsWritten - eventsHandled;
    mOutstandingWakeUpEvents = outstanding < 0 ? 0 : static_cast<uint32_t>(outstanding);

    if (eventsWritten > 0) {
        mAutoReleaseWakeLockTime =
                ::android::uptimeMillis() + static_cast<int64_t>(WAKE_LOCK_TIMEOUT_SECONDS) * 1000;
    }

    if (!mHasWakeLock && mOutstandingWakeUpEvents > 0 &&
        acquire_wake_lock(PARTIAL_WAKE_LOCK, kWakeLockName) == 0) {
        mHasWakeLock = true;
    } else if (mHasWakeLock) {
        // released by itself WAKE_LOCK_TIMEOUT_SECONDS after the last WAKE_UP event
        if (::android::uptimeMillis() > mAutoReleaseWakeLockTime) {
            ALOGD("no events read from the wake lock FMQ for %d seconds, releasing the wake lock",
                  WAKE_LOCK_TIMEOUT_SECONDS);
            mOutstandingWakeUpEvents = 0;
        }
        if (mOutstandingWakeUpEvents == 0 && release_wake_lock(kWakeLockName) == 0) {
            mHasWakeLock = false;
        }
    }
}

}  // namespace aidl::android::hardware::sensors::cappu
