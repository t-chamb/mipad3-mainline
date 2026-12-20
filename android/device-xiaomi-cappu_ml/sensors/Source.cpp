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

#define LOG_TAG "sensors-cappu"

#include "Source.h"

#include <sched.h>
#include <string.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include <log/log.h>
#include <utils/SystemClock.h>

namespace aidl::android::hardware::sensors::cappu {

namespace {

// Slowest polling offered. Any period works for a polled sensor; a second is as slow
// as anything in the framework asks for.
constexpr int32_t kMaxDelayUs = 1000 * 1000;

constexpr const char* kAxes[] = {"x", "y", "z"};

bool sameValue(double a, double b) {
    return std::fabs(a - b) <= 1e-9 * std::max(std::fabs(a), std::fabs(b));
}

}  // namespace

void Source::start() {
    mThread = std::thread(&Source::run, this);
}

void Source::stop() {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mStop = true;
    }
    mWakeUp.notify_all();
    if (mThread.joinable()) mThread.join();
}

void Source::subscribe(SampleListener* listener, int64_t periodNs) {
    std::lock_guard<std::mutex> lock(mMutex);
    periodNs = std::clamp<int64_t>(periodNs, mMinDelayUs * 1000LL, mMaxDelayUs * 1000LL);
    int64_t nextNs = 0;
    auto it = mListeners.find(listener);
    if (it != mListeners.end() && !it->second.follower && it->second.nextNs != 0) {
        // the new period counts from the sample it had last
        nextNs = it->second.nextNs - it->second.periodNs + periodNs;
    }
    mListeners[listener] = {.follower = false, .periodNs = periodNs, .nextNs = nextNs};
    updatePeriodLocked();
}

void Source::follow(SampleListener* listener) {
    std::lock_guard<std::mutex> lock(mMutex);
    mListeners[listener] = {.follower = true, .periodNs = 0, .nextNs = 0};
    updatePeriodLocked();
}

void Source::unsubscribe(SampleListener* listener) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mListeners.erase(listener) != 0) updatePeriodLocked();
}

void Source::updatePeriodLocked() {
    int64_t periodNs = 0;
    for (const auto& [listener, subscription] : mListeners) {
        if (subscription.follower) continue;
        periodNs =
                periodNs == 0 ? subscription.periodNs : std::min(periodNs, subscription.periodNs);
    }
    if (periodNs == mPeriodNs) return;

    if (mPeriodNs == 0) {
        // it was idle: read at once
        mNextReadNs = ::android::elapsedRealtimeNano();
    } else if (periodNs != 0) {
        // the new period counts from the last read
        mNextReadNs = mLastReadNs + periodNs;
    }
    mPeriodNs = periodNs;
    if (periodNs != 0) setHardwarePeriod(periodNs);
    mWakeUp.notify_all();
}

void Source::run() {
    // the lowest real-time priority, as the example HAL of hardware/interfaces has it
    // (the rc file's rlimit allows it)
    struct sched_param param = {.sched_priority = 1};
    if (sched_setscheduler(0, SCHED_FIFO, &param) != 0) {
        ALOGW("%s: cannot use SCHED_FIFO: %s", mName.c_str(), strerror(errno));
    }

    std::unique_lock<std::mutex> lock(mMutex);
    std::vector<SampleListener*> due;
    while (!mStop) {
        if (mPeriodNs == 0) {
            mWakeUp.wait(lock, [this] { return mPeriodNs != 0 || mStop; });
            continue;
        }
        int64_t now = ::android::elapsedRealtimeNano();
        if (now < mNextReadNs) {
            mWakeUp.wait_for(lock, std::chrono::nanoseconds(mNextReadNs - now));
            continue;
        }

        const int64_t readDueNs = mNextReadNs;
        lock.unlock();
        Sample sample;
        int64_t begin = ::android::elapsedRealtimeNano();
        bool ok = read(&sample.values);
        int64_t end = ::android::elapsedRealtimeNano();
        // A read takes one I2C transfer per axis, the magnetometer a conversion per
        // axis on top: the sample is as old as the middle of it.
        sample.timestampNs = begin + (end - begin) / 2;
        lock.lock();

        mLastReadNs = begin;
        // Next read a period after this one was due, unless subscribe() moved it
        // meanwhile; after a stall, a period from now instead of a burst.
        if (mNextReadNs == readDueNs && mPeriodNs != 0) {
            mNextReadNs = readDueNs + mPeriodNs;
            if (mNextReadNs <= end) mNextReadNs = end + mPeriodNs;
        }
        if (!ok) continue;

        // A listener with a longer period than the source's gets the first sample of
        // each of its periods; up to half a polling period early counts as on time, so
        // that the jitter of the polling never makes it skip one.
        due.clear();
        for (auto& [listener, subscription] : mListeners) {
            if (!subscription.follower) {
                if (subscription.nextNs != 0 &&
                    sample.timestampNs + mPeriodNs / 2 < subscription.nextNs) {
                    continue;
                }
                int64_t nextNs =
                        (subscription.nextNs != 0 ? subscription.nextNs : sample.timestampNs) +
                        subscription.periodNs;
                // behind (after a stall): a period from this sample on
                if (nextNs <= sample.timestampNs)
                    nextNs = sample.timestampNs + subscription.periodNs;
                subscription.nextNs = nextNs;
            }
            due.push_back(listener);
        }

        lock.unlock();
        for (SampleListener* listener : due) listener->onSample(sample);
        lock.lock();
    }
}

std::unique_ptr<IioVectorSource> IioVectorSource::create(const VectorSourceSpec& spec) {
    auto device = IioDevice::find(spec.chips);
    if (!device) {
        ALOGE("%s: no IIO device", spec.name.c_str());
        return nullptr;
    }
    std::unique_ptr<IioVectorSource> source(new IioVectorSource(spec, std::move(*device)));
    if (!source->init()) return nullptr;
    source->start();
    return source;
}

IioVectorSource::IioVectorSource(const VectorSourceSpec& spec, IioDevice device)
    : Source(spec.name), mSpec(spec), mDevice(std::move(device)) {}

bool IioVectorSource::init() {
    mPrefix = "in_" + mSpec.channelType;

    std::array<double, 3> maxRaw;
    for (size_t i = 0; i < 3; i++) {
        std::string channel = mPrefix + "_" + kAxes[i];
        mRaw[i] = SysfsValue(mDevice.attr(channel + "_raw"));
        if (!mRaw[i].isOpen()) return false;
        auto max = mDevice.maxRaw(channel);
        if (!max) ALOGW("%s: no scan type for %s, taking 16 bits", mName.c_str(), channel.c_str());
        maxRaw[i] = max.value_or(32767);
    }
    double smallestMaxRaw = *std::min_element(maxRaw.begin(), maxRaw.end());

    // Range: the finest scale that still covers what Android requires.
    std::string scaleAttr = mPrefix + "_scale";
    auto scales = mDevice.readAvailable(scaleAttr + "_available");
    if (!scales.empty() && mDevice.has(scaleAttr)) {
        const AvailableValue* pick = &scales.back();
        for (const auto& scale : scales) {
            if (smallestMaxRaw * scale.value * mSpec.toAndroid >= mSpec.minRange) {
                pick = &scale;
                break;
            }
        }
        auto current = mDevice.readNumber(scaleAttr);
        if (!current || !sameValue(*current, pick->value)) mDevice.write(scaleAttr, pick->text);
    }

    double maxRange = INFINITY, resolution = 0;
    for (size_t i = 0; i < 3; i++) {
        std::string channel = mPrefix + "_" + kAxes[i];
        auto attr = mDevice.firstOf({channel + "_scale", scaleAttr});
        auto scale = attr ? mDevice.readNumber(*attr) : std::nullopt;
        if (!scale) {
            ALOGE("%s: no scale for %s", mName.c_str(), channel.c_str());
            return false;
        }
        mScale[i] = *scale * mSpec.toAndroid;
        auto offsetAttr = mDevice.firstOf({channel + "_offset", mPrefix + "_offset"});
        mOffset[i] = offsetAttr ? mDevice.readNumber(*offsetAttr).value_or(0) : 0;
        maxRange = std::min(maxRange, maxRaw[i] * std::fabs(mScale[i]));
        resolution = std::max(resolution, std::fabs(mScale[i]));
    }

    mMatrix = mDevice.mountMatrix(mSpec.channelType);

    // The output data rates the chip may be set to. The BMI160's accelerometer only
    // runs below 12.5 Hz with undersampling, which its driver never turns on: with it
    // off, the datasheet (BST-BMI160-DS000, 2.4.1.1) calls a lower rate an error, and
    // the data stop updating.
    mFrequencyAttr = mDevice.firstOf({mPrefix + "_sampling_frequency", "sampling_frequency"});
    if (auto available = mDevice.firstOf(
                {mPrefix + "_sampling_frequency_available", "sampling_frequency_available"})) {
        for (const auto& frequency : mDevice.readAvailable(*available)) {
            if (frequency.value >= mSpec.minHardwareRateHz) mFrequencies.push_back(frequency);
        }
    }
    int32_t minDelayUs = mSpec.minDelayFloorUs;
    if (mFrequencyAttr && !mFrequencies.empty()) {
        minDelayUs = std::max<int32_t>(minDelayUs, std::ceil(1e6 / mFrequencies.back().value));
    }

    mMinDelayUs = minDelayUs;
    mMaxDelayUs = std::max(kMaxDelayUs, minDelayUs);
    mMaxRange = static_cast<float>(maxRange);
    mResolution = static_cast<float>(resolution);

    ALOGI("%s: %s, range %g, resolution %g, %d..%d us, matrix %g %g %g; %g %g %g; %g %g %g",
          mName.c_str(), mDevice.dir().c_str(), maxRange, resolution, mMinDelayUs, mMaxDelayUs,
          mMatrix[0], mMatrix[1], mMatrix[2], mMatrix[3], mMatrix[4], mMatrix[5], mMatrix[6],
          mMatrix[7], mMatrix[8]);
    return true;
}

void IioVectorSource::setHardwarePeriod(int64_t periodNs) {
    if (!mFrequencyAttr || mFrequencies.empty()) return;
    // At least twice the polling rate, so that two polls in a row do not read the same
    // conversion; the slowest rate that does it, and never one the chip may not run at.
    double wanted = 2e9 / periodNs;
    const AvailableValue* pick = &mFrequencies.back();
    for (const auto& frequency : mFrequencies) {
        if (frequency.value >= wanted) {
            pick = &frequency;
            break;
        }
    }
    if (pick->text != mFrequencySet && mDevice.write(*mFrequencyAttr, pick->text)) {
        mFrequencySet = pick->text;
    }
}

bool IioVectorSource::read(Vec3* values) {
    std::array<double, 3> chip;
    for (size_t i = 0; i < 3; i++) {
        auto raw = mRaw[i].read();
        if (!raw) {
            ALOGW("%s: cannot read %s", mName.c_str(), mRaw[i].path().c_str());
            return false;
        }
        chip[i] = (*raw + mOffset[i]) * mScale[i];
    }
    // into the device frame: row i of the mount matrix gives axis i
    for (size_t i = 0; i < 3; i++) {
        (*values)[i] = static_cast<float>(mMatrix[3 * i] * chip[0] + mMatrix[3 * i + 1] * chip[1] +
                                          mMatrix[3 * i + 2] * chip[2]);
    }
    return true;
}

std::unique_ptr<IioLightSource> IioLightSource::create(const LightSourceSpec& spec) {
    auto device = IioDevice::find(spec.chips);
    if (!device) {
        ALOGE("%s: no IIO device", spec.name.c_str());
        return nullptr;
    }
    std::unique_ptr<IioLightSource> source(new IioLightSource(spec, std::move(*device)));
    if (!source->init()) return nullptr;
    source->start();
    return source;
}

IioLightSource::IioLightSource(const LightSourceSpec& spec, IioDevice device)
    : Source(spec.name), mSpec(spec), mDevice(std::move(device)) {}

bool IioLightSource::init() {
    if (!mSpec.calibscale.empty() && mDevice.has("in_illuminance_calibscale")) {
        auto current = mDevice.readString("in_illuminance_calibscale");
        if (!current || *current != mSpec.calibscale) {
            mDevice.write("in_illuminance_calibscale", mSpec.calibscale);
        }
    }

    // processed lux if the driver offers it, else (raw + offset) * scale
    if (auto input = mDevice.firstOf({"in_illuminance_input", "in_illuminance0_input"})) {
        mValue = SysfsValue(mDevice.attr(*input));
    } else if (auto raw = mDevice.firstOf({"in_illuminance_raw", "in_illuminance0_raw"})) {
        std::string channel = raw->substr(0, raw->size() - strlen("_raw"));
        mValue = SysfsValue(mDevice.attr(*raw));
        if (auto attr = mDevice.firstOf({channel + "_scale", "in_illuminance_scale"})) {
            mScale = mDevice.readNumber(*attr).value_or(1);
        }
        if (auto attr = mDevice.firstOf({channel + "_offset", "in_illuminance_offset"})) {
            mOffset = mDevice.readNumber(*attr).value_or(0);
        }
    } else {
        ALOGE("%s: no illuminance channel in %s", mName.c_str(), mDevice.dir().c_str());
        return false;
    }
    if (!mValue.isOpen()) return false;

    // a new value per integration time at most
    int32_t minDelayUs = mSpec.minDelayFloorUs;
    if (auto it = mDevice.readNumber("in_illuminance_integration_time")) {
        minDelayUs = std::max<int32_t>(minDelayUs, std::ceil(*it * 1e6));
    }

    mMinDelayUs = minDelayUs;
    mMaxDelayUs = std::max(kMaxDelayUs, minDelayUs);
    mMaxRange = mSpec.maxRange;
    mResolution = mSpec.resolution;

    ALOGI("%s: %s, %s, %d..%d us", mName.c_str(), mDevice.dir().c_str(), mValue.path().c_str(),
          mMinDelayUs, mMaxDelayUs);
    return true;
}

bool IioLightSource::read(Vec3* values) {
    auto value = mValue.read();
    if (!value) {
        ALOGW("%s: cannot read %s", mName.c_str(), mValue.path().c_str());
        return false;
    }
    *values = {static_cast<float>((*value + mOffset) * mScale), 0, 0};
    return true;
}

}  // namespace aidl::android::hardware::sensors::cappu
