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

#include "Calibration.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>

#include <android-base/file.h>
#include <android-base/unique_fd.h>
#include <log/log.h>

namespace aidl::android::hardware::sensors::cappu {

namespace {

// --- Gyroscope --------------------------------------------------------------------
//
// The samples are cut into windows of at least a second and ten samples. A window is
// still when the variance of every axis stays under the limits below, of the
// gyroscope and, if it runs, of the accelerometer (which sees the knocks). After five
// seconds of still windows in a row, their mean is an estimate of the bias. Within
// those five seconds the accelerometer's mean must stay where it was in the first
// window: a slow, steady turn about any axis but the vertical one tilts gravity, which
// a window's variance alone misses below about 2 degree/s. A turn about the vertical
// cannot be told from a bias by these sensors; against it, the first estimate after
// the HAL starts replaces the saved bias (which may be from another temperature) and
// later ones move the bias only part of the way.
//
// At rest the tablet's BMI160 shows a variance near 1e-6 (rad/s)^2 per axis and
// 1e-4 to 4e-4 (m/s^2)^2; the limits are those of the Nexus sensor hub's gyroscope
// calibration for the same chip, well above that and below what a hand-held tablet
// shows. Its bias at rest was 0.4 degree/s per axis, so 0.1 rad/s (5.7 degree/s)
// is plenty for the sanity limit.
constexpr int64_t kWindowNs = 1'000'000'000;
constexpr size_t kMinWindowSamples = 10;
constexpr size_t kMinAccelerometerSamples = 5;
constexpr double kGyroscopeVarianceLimit = 5e-5;      // (rad/s)^2
constexpr double kAccelerometerVarianceLimit = 8e-3;  // (m/s^2)^2
constexpr int64_t kStillPeriodNs = 5'000'000'000;
// about 0.6 degree of tilt; a window's mean has a noise of about 0.01 m/s^2
constexpr float kMaxGravityDrift = 0.1f;  // m/s^2, any axis
// longer without a sample (the gyroscope was off): start afresh
constexpr int64_t kMaxGapNs = 1'500'000'000;
constexpr float kMaxGyroscopeBias = 0.1f;  // rad/s, any axis
constexpr float kGyroscopeSmoothing = 0.3f;
// saved again once the bias has moved this much (the BMI160's drifts about 1e-3 rad/s
// per kelvin), which keeps flash writes rare
constexpr float kGyroscopeSaveDelta = 1e-3f;  // rad/s
constexpr const char* kGyroscopeKey = "gyroscope_bias";

// --- Magnetometer -----------------------------------------------------------------
//
// Up to 32 readings are kept, each at least 10 uT from all the others, so that they
// spread over the orientations the tablet has been in rather than pile up where it
// lies; a new one replaces the oldest. After every few new ones, a sphere is fitted to
// them by least squares: its centre is the hard-iron offset, its radius the strength of
// the earth's field. The fit is used only if the readings cover enough of the sphere
// (on every axis they span at least its radius, about 60 degrees of turn), the radius
// is one the earth's field has (it is 22 to 67 uT on the surface), the readings lie on
// the sphere to within 15 % of the radius, and the offset is one this magnetometer can
// have.
constexpr size_t kMaxPoints = 32;
constexpr float kMinPointDistance = 10;  // uT
constexpr size_t kMinFitPoints = 16;
constexpr size_t kRefitPoints = 4;      // new readings between two fits
constexpr double kMinFieldRadius = 20;  // uT
constexpr double kMaxFieldRadius = 80;  // uT
constexpr double kMaxOffset = 1000;     // uT
constexpr double kMinSpanRadii = 1.0;
constexpr double kMaxResidual = 0.15;  // root mean square, in radii
constexpr double kHighAccuracyResidual = 0.05;
constexpr float kMagnetometerSaveDelta = 1;                      // uT
constexpr const char* kMagnetometerKey = "magnetometer_offset";  // x y z, and the radius

// --- Store ------------------------------------------------------------------------

// at most one write of the file in this time
constexpr std::chrono::seconds kMinWriteInterval(10);

float maxDifference(const Vec3& a, const Vec3& b) {
    float max = 0;
    for (size_t i = 0; i < 3; i++) max = std::max(max, std::fabs(a[i] - b[i]));
    return max;
}

// Solves a x = b for four unknowns by Gaussian elimination with partial pivoting; false
// if the system is (nearly) singular.
using Matrix4 = std::array<std::array<double, 4>, 4>;
using Vector4 = std::array<double, 4>;
bool solve(Matrix4 a, Vector4 b, Vector4* x) {
    double scale = 0;
    for (const auto& row : a) {
        for (double v : row) scale = std::max(scale, std::fabs(v));
    }
    if (scale == 0) return false;
    for (size_t col = 0; col < 4; col++) {
        size_t pivot = col;
        for (size_t row = col + 1; row < 4; row++) {
            if (std::fabs(a[row][col]) > std::fabs(a[pivot][col])) pivot = row;
        }
        if (std::fabs(a[pivot][col]) <= 1e-12 * scale) return false;
        std::swap(a[col], a[pivot]);
        std::swap(b[col], b[pivot]);
        for (size_t row = col + 1; row < 4; row++) {
            double factor = a[row][col] / a[col][col];
            for (size_t k = col; k < 4; k++) a[row][k] -= factor * a[col][k];
            b[row] -= factor * b[col];
        }
    }
    for (size_t row = 4; row-- > 0;) {
        double sum = b[row];
        for (size_t k = row + 1; k < 4; k++) sum -= a[row][k] * (*x)[k];
        (*x)[row] = sum / a[row][row];
    }
    return true;
}

}  // namespace

CalibrationStore::CalibrationStore(std::string path) : mPath(std::move(path)) {
    std::string content;
    if (!::android::base::ReadFileToString(mPath, &content)) {
        if (errno != ENOENT) ALOGW("cannot read %s: %s", mPath.c_str(), strerror(errno));
    } else {
        std::istringstream lines(content);
        std::string line;
        while (std::getline(lines, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream fields(line);
            std::string key;
            fields >> key;
            std::vector<float> values;
            float value;
            while (fields >> value) {
                if (std::isfinite(value)) values.push_back(value);
            }
            if (!key.empty()) mValues[key] = std::move(values);
        }
    }
    mThread = std::thread(&CalibrationStore::writer, this);
}

CalibrationStore::~CalibrationStore() {
    stop();
}

void CalibrationStore::stop() {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mStop = true;
    }
    mWakeUp.notify_all();
    if (mThread.joinable()) mThread.join();
}

std::optional<std::vector<float>> CalibrationStore::load(const std::string& key,
                                                         size_t count) const {
    std::lock_guard<std::mutex> lock(mMutex);
    auto it = mValues.find(key);
    if (it == mValues.end() || it->second.size() != count) return std::nullopt;
    return it->second;
}

void CalibrationStore::save(const std::string& key, const std::vector<float>& values) {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mValues[key] = values;
        mDirty = true;
    }
    mWakeUp.notify_all();
}

void CalibrationStore::writer() {
    std::unique_lock<std::mutex> lock(mMutex);
    while (true) {
        mWakeUp.wait(lock, [this] { return mDirty || mStop; });
        if (mDirty) {
            auto values = mValues;
            mDirty = false;
            lock.unlock();
            writeFile(values);
            lock.lock();
        }
        if (mStop) {
            // a save that came in while the file was written is written before the end
            if (!mDirty) return;
            continue;
        }
        // later saves wait for the end of the interval, or for stop()
        mWakeUp.wait_for(lock, kMinWriteInterval, [this] { return mStop; });
    }
}

bool CalibrationStore::writeFile(const std::map<std::string, std::vector<float>>& values) const {
    std::string content = "# sensor calibration, android.hardware.sensors-service.cappu\n";
    for (const auto& [key, numbers] : values) {
        content += key;
        for (float number : numbers) {
            char text[32];
            snprintf(text, sizeof(text), " %.9g", number);
            content += text;
        }
        content += "\n";
    }

    // a new file renamed over the old one, so that a crash leaves one or the other
    std::string temporary = mPath + ".new";
    ::android::base::unique_fd fd(TEMP_FAILURE_RETRY(
            open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0660)));
    if (!fd.ok()) {
        ALOGE("cannot create %s: %s", temporary.c_str(), strerror(errno));
        return false;
    }
    if (!::android::base::WriteStringToFd(content, fd) || fsync(fd.get()) != 0) {
        ALOGE("cannot write %s: %s", temporary.c_str(), strerror(errno));
        unlink(temporary.c_str());
        return false;
    }
    fd.reset();
    if (rename(temporary.c_str(), mPath.c_str()) != 0) {
        ALOGE("cannot rename %s to %s: %s", temporary.c_str(), mPath.c_str(), strerror(errno));
        unlink(temporary.c_str());
        return false;
    }
    ::android::base::unique_fd dir(TEMP_FAILURE_RETRY(
            open(::android::base::Dirname(mPath).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
    if (dir.ok()) fsync(dir.get());
    return true;
}

void AxisStatistics::add(const Vec3& values) {
    mCount++;
    for (size_t i = 0; i < 3; i++) {
        mSum[i] += values[i];
        mSumOfSquares[i] += static_cast<double>(values[i]) * values[i];
    }
}

void AxisStatistics::add(const AxisStatistics& other) {
    mCount += other.mCount;
    for (size_t i = 0; i < 3; i++) {
        mSum[i] += other.mSum[i];
        mSumOfSquares[i] += other.mSumOfSquares[i];
    }
}

Vec3 AxisStatistics::mean() const {
    Vec3 mean{};
    if (mCount == 0) return mean;
    for (size_t i = 0; i < 3; i++) mean[i] = static_cast<float>(mSum[i] / mCount);
    return mean;
}

double AxisStatistics::maxVariance() const {
    if (mCount == 0) return 0;
    double max = 0;
    for (size_t i = 0; i < 3; i++) {
        double mean = mSum[i] / mCount;
        max = std::max(max, mSumOfSquares[i] / mCount - mean * mean);
    }
    return max;
}

GyroCalibration::GyroCalibration(CalibrationStore* store, bool useAccelerometer)
    : mStore(store),
      mUseAccelerometer(useAccelerometer),
      mGyroscopeInput([this](const Sample& sample) { addGyroscope(sample); }),
      mAccelerometerInput([this](const Sample& sample) { addAccelerometer(sample); }),
      mStatus(SensorStatus::ACCURACY_LOW) {
    if (auto saved = mStore->load(kGyroscopeKey, 3)) {
        Vec3 bias = {(*saved)[0], (*saved)[1], (*saved)[2]};
        if (maxDifference(bias, {}) <= kMaxGyroscopeBias) {
            mBias = mSavedBias = bias;
            // from an earlier run, maybe at another temperature
            mStatus = SensorStatus::ACCURACY_MEDIUM;
            ALOGI("gyroscope: saved bias %g %g %g rad/s", bias[0], bias[1], bias[2]);
        }
    }
}

void GyroCalibration::get(Vec3* bias, SensorStatus* status) const {
    std::lock_guard<std::mutex> lock(mMutex);
    *bias = mBias;
    *status = mStatus;
}

void GyroCalibration::resetLocked() {
    mWindow.reset();
    mAccelerometerWindow.reset();
    mStill.reset();
}

void GyroCalibration::addAccelerometer(const Sample& sample) {
    std::lock_guard<std::mutex> lock(mMutex);
    mAccelerometerWindow.add(sample.values);
}

void GyroCalibration::addGyroscope(const Sample& sample) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mLastSampleNs != 0 && sample.timestampNs - mLastSampleNs > kMaxGapNs) resetLocked();
    mLastSampleNs = sample.timestampNs;

    if (mWindow.count() == 0) mWindowStartNs = sample.timestampNs;
    mWindow.add(sample.values);
    if (sample.timestampNs - mWindowStartNs < kWindowNs || mWindow.count() < kMinWindowSamples) {
        return;
    }

    // the window is complete: was the tablet still?
    bool still = mWindow.maxVariance() < kGyroscopeVarianceLimit &&
                 maxDifference(mWindow.mean(), {}) < kMaxGyroscopeBias;
    if (mUseAccelerometer) {
        still = still && mAccelerometerWindow.count() >= kMinAccelerometerSamples &&
                mAccelerometerWindow.maxVariance() < kAccelerometerVarianceLimit;
    }
    if (still) {
        Vec3 gravity = mAccelerometerWindow.mean();
        if (mStill.count() != 0 && mUseAccelerometer &&
            maxDifference(gravity, mStillGravity) > kMaxGravityDrift) {
            // tilted since the still period began: a new one begins with this window
            mStill.reset();
        }
        if (mStill.count() == 0) {
            mStillStartNs = mWindowStartNs;
            mStillGravity = gravity;
        }
        mStill.add(mWindow);
        if (sample.timestampNs - mStillStartNs >= kStillPeriodNs) {
            updateLocked(mStill.mean());
            mStill.reset();
        }
    } else {
        mStill.reset();
    }
    mWindow.reset();
    mAccelerometerWindow.reset();
}

void GyroCalibration::updateLocked(const Vec3& estimate) {
    if (!mEstimatedThisRun) {
        mBias = estimate;
        mEstimatedThisRun = true;
    } else {
        for (size_t i = 0; i < 3; i++) mBias[i] += kGyroscopeSmoothing * (estimate[i] - mBias[i]);
    }
    mStatus = SensorStatus::ACCURACY_HIGH;
    ALOGV("gyroscope: estimate %g %g %g, bias %g %g %g rad/s", estimate[0], estimate[1],
          estimate[2], mBias[0], mBias[1], mBias[2]);

    if (maxDifference(mBias, mSavedBias) >= kGyroscopeSaveDelta) {
        mStore->save(kGyroscopeKey, {mBias[0], mBias[1], mBias[2]});
        mSavedBias = mBias;
        ALOGI("gyroscope: bias %g %g %g rad/s", mBias[0], mBias[1], mBias[2]);
    }
}

MagCalibration::MagCalibration(CalibrationStore* store)
    : mStore(store),
      mInput([this](const Sample& sample) { add(sample); }),
      mStatus(SensorStatus::UNRELIABLE) {
    mPoints.reserve(kMaxPoints);
    if (auto saved = mStore->load(kMagnetometerKey, 4)) {
        Vec3 offset = {(*saved)[0], (*saved)[1], (*saved)[2]};
        float radius = (*saved)[3];
        if (std::hypot(offset[0], offset[1], offset[2]) <= kMaxOffset &&
            radius >= kMinFieldRadius && radius <= kMaxFieldRadius) {
            mOffset = mSavedOffset = offset;
            // from an earlier run: the tablet may have been magnetised since
            mStatus = SensorStatus::ACCURACY_MEDIUM;
            ALOGI("magnetometer: saved offset %g %g %g uT", offset[0], offset[1], offset[2]);
        }
    }
}

void MagCalibration::get(Vec3* bias, SensorStatus* status) const {
    std::lock_guard<std::mutex> lock(mMutex);
    *bias = mOffset;
    *status = mStatus;
}

void MagCalibration::add(const Sample& sample) {
    std::lock_guard<std::mutex> lock(mMutex);
    for (const Vec3& point : mPoints) {
        float dx = point[0] - sample.values[0];
        float dy = point[1] - sample.values[1];
        float dz = point[2] - sample.values[2];
        if (dx * dx + dy * dy + dz * dz < kMinPointDistance * kMinPointDistance) return;
    }
    if (mPoints.size() < kMaxPoints) {
        mPoints.push_back(sample.values);
    } else {
        mPoints[mOldest] = sample.values;
        mOldest = (mOldest + 1) % kMaxPoints;
    }
    if (++mNewPoints >= kRefitPoints && mPoints.size() >= kMinFitPoints) {
        mNewPoints = 0;
        fitLocked();
    }
}

void MagCalibration::fitLocked() {
    const size_t n = mPoints.size();

    // Around the centroid, for the conditioning: |q - c'|^2 = r^2 for q = p - centroid
    // is linear in c' and k = r^2 - |c'|^2, as 2 q.c' + k = |q|^2.
    std::array<double, 3> centroid{};
    for (const Vec3& p : mPoints) {
        for (size_t i = 0; i < 3; i++) centroid[i] += p[i];
    }
    for (double& c : centroid) c /= n;

    Matrix4 normal{};
    Vector4 rhs{};
    for (const Vec3& p : mPoints) {
        Vector4 row = {2 * (p[0] - centroid[0]), 2 * (p[1] - centroid[1]), 2 * (p[2] - centroid[2]),
                       1};
        double target = (row[0] * row[0] + row[1] * row[1] + row[2] * row[2]) / 4;
        for (size_t i = 0; i < 4; i++) {
            for (size_t j = 0; j < 4; j++) normal[i][j] += row[i] * row[j];
            rhs[i] += row[i] * target;
        }
    }
    Vector4 solution;
    if (!solve(normal, rhs, &solution)) return;

    std::array<double, 3> centre;
    double radiusSquared = solution[3];
    for (size_t i = 0; i < 3; i++) {
        centre[i] = centroid[i] + solution[i];
        radiusSquared += solution[i] * solution[i];
    }
    if (radiusSquared <= 0) return;
    const double radius = std::sqrt(radiusSquared);

    double squaredError = 0;
    std::array<double, 3> low = {INFINITY, INFINITY, INFINITY};
    std::array<double, 3> high = {-INFINITY, -INFINITY, -INFINITY};
    for (const Vec3& p : mPoints) {
        double d = std::hypot(p[0] - centre[0], p[1] - centre[1], p[2] - centre[2]);
        squaredError += (d - radius) * (d - radius);
        for (size_t i = 0; i < 3; i++) {
            low[i] = std::min<double>(low[i], p[i]);
            high[i] = std::max<double>(high[i], p[i]);
        }
    }
    const double residual = std::sqrt(squaredError / n) / radius;
    double minSpan = INFINITY;
    for (size_t i = 0; i < 3; i++) minSpan = std::min(minSpan, high[i] - low[i]);
    const double offset = std::hypot(centre[0], centre[1], centre[2]);

    ALOGV("magnetometer: fit of %zu: centre %g %g %g, radius %g, residual %g, span %g", n,
          centre[0], centre[1], centre[2], radius, residual, minSpan);
    if (minSpan < kMinSpanRadii * radius || radius < kMinFieldRadius || radius > kMaxFieldRadius ||
        residual > kMaxResidual || offset > kMaxOffset) {
        return;
    }

    mOffset = {static_cast<float>(centre[0]), static_cast<float>(centre[1]),
               static_cast<float>(centre[2])};
    mStatus = residual <= kHighAccuracyResidual ? SensorStatus::ACCURACY_HIGH
                                                : SensorStatus::ACCURACY_MEDIUM;
    if (maxDifference(mOffset, mSavedOffset) >= kMagnetometerSaveDelta) {
        mStore->save(kMagnetometerKey,
                     {mOffset[0], mOffset[1], mOffset[2], static_cast<float>(radius)});
        mSavedOffset = mOffset;
        ALOGI("magnetometer: offset %g %g %g uT, field %g uT, residual %.3f", mOffset[0],
              mOffset[1], mOffset[2], radius, residual);
    }
}

}  // namespace aidl::android::hardware::sensors::cappu
