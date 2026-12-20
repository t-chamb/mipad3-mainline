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

#include "Iio.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include <android-base/file.h>
#include <android-base/strings.h>
#include <log/log.h>

namespace aidl::android::hardware::sensors::cappu {

namespace {

constexpr char kIioDevicesDir[] = "/sys/bus/iio/devices";
constexpr char kIioDevicePrefix[] = "iio:device";

std::optional<double> parseNumber(const std::string& text) {
    const char* begin = text.c_str();
    char* end = nullptr;
    errno = 0;
    double value = strtod(begin, &end);
    if (end == begin || errno != 0 || !std::isfinite(value)) return std::nullopt;
    return value;
}

std::optional<std::string> readTrimmed(const std::string& path) {
    std::string content;
    if (!::android::base::ReadFileToString(path, &content)) return std::nullopt;
    return ::android::base::Trim(content);
}

}  // namespace

SysfsValue::SysfsValue(const std::string& path)
    : mPath(path), mFd(TEMP_FAILURE_RETRY(open(path.c_str(), O_RDONLY | O_CLOEXEC))) {
    if (!mFd.ok()) ALOGE("cannot open %s: %s", path.c_str(), strerror(errno));
}

std::optional<double> SysfsValue::read() const {
    char buf[64];
    ssize_t n = TEMP_FAILURE_RETRY(pread(mFd.get(), buf, sizeof(buf) - 1, 0));
    if (n <= 0) return std::nullopt;
    buf[n] = '\0';
    return parseNumber(buf);
}

std::optional<IioDevice> IioDevice::find(const std::vector<std::string>& names) {
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(kIioDevicesDir), closedir);
    if (!dir) {
        ALOGE("cannot open %s: %s", kIioDevicesDir, strerror(errno));
        return std::nullopt;
    }

    // In the order of the device numbers, so that a second match (there should be none)
    // always loses to the same first one.
    std::vector<std::string> entries;
    while (const struct dirent* ent = readdir(dir.get())) {
        if (::android::base::StartsWith(ent->d_name, kIioDevicePrefix)) {
            entries.emplace_back(ent->d_name);
        }
    }
    std::sort(entries.begin(), entries.end(), [](const std::string& a, const std::string& b) {
        return atoi(a.c_str() + strlen(kIioDevicePrefix)) <
               atoi(b.c_str() + strlen(kIioDevicePrefix));
    });

    for (const auto& entry : entries) {
        std::string link = std::string(kIioDevicesDir) + "/" + entry;
        std::string real;
        if (!::android::base::Realpath(link, &real)) continue;

        auto name = readTrimmed(real + "/name");
        if (!name) continue;
        auto parentName = readTrimmed(::android::base::Dirname(real) + "/name");

        for (const auto& wanted : names) {
            if (*name == wanted || (parentName && *parentName == wanted)) {
                ALOGI("%s: %s (%s)", wanted.c_str(), real.c_str(), name->c_str());
                return IioDevice(real, *name);
            }
        }
    }
    return std::nullopt;
}

bool IioDevice::has(const std::string& attribute) const {
    return access(attr(attribute).c_str(), F_OK) == 0;
}

std::optional<std::string> IioDevice::readString(const std::string& attribute) const {
    return readTrimmed(attr(attribute));
}

std::optional<double> IioDevice::readNumber(const std::string& attribute) const {
    auto text = readString(attribute);
    if (!text) return std::nullopt;
    return parseNumber(*text);
}

bool IioDevice::write(const std::string& attribute, const std::string& value) const {
    std::string path = attr(attribute);
    ::android::base::unique_fd fd(TEMP_FAILURE_RETRY(open(path.c_str(), O_WRONLY | O_CLOEXEC)));
    if (!fd.ok()) {
        ALOGE("cannot open %s for writing: %s", path.c_str(), strerror(errno));
        return false;
    }
    if (!::android::base::WriteStringToFd(value, fd)) {
        ALOGE("cannot write \"%s\" to %s: %s", value.c_str(), path.c_str(), strerror(errno));
        return false;
    }
    return true;
}

std::optional<std::string> IioDevice::firstOf(const std::vector<std::string>& attributes) const {
    for (const auto& attribute : attributes) {
        if (has(attribute)) return attribute;
    }
    return std::nullopt;
}

std::vector<AvailableValue> IioDevice::readAvailable(const std::string& attribute) const {
    std::vector<AvailableValue> values;
    auto text = readString(attribute);
    if (!text) return values;
    for (const auto& token : ::android::base::Tokenize(*text, " \t\n,")) {
        if (auto value = parseNumber(token)) values.push_back({*value, token});
    }
    std::sort(values.begin(), values.end(),
              [](const AvailableValue& a, const AvailableValue& b) { return a.value < b.value; });
    return values;
}

MountMatrix IioDevice::mountMatrix(const std::string& type) const {
    MountMatrix identity = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    auto attribute = firstOf({"in_" + type + "_mount_matrix", "in_mount_matrix", "mount_matrix"});
    if (!attribute) return identity;
    auto text = readString(*attribute);
    if (!text) return identity;

    // "x0, y0, z0; x1, y1, z1; x2, y2, z2"
    auto tokens = ::android::base::Tokenize(*text, " \t\n,;");
    if (tokens.size() != identity.size()) {
        ALOGE("%s: cannot parse \"%s\", using the identity", attr(*attribute).c_str(),
              text->c_str());
        return identity;
    }
    MountMatrix matrix;
    for (size_t i = 0; i < matrix.size(); i++) {
        auto value = parseNumber(tokens[i]);
        if (!value) {
            ALOGE("%s: cannot parse \"%s\", using the identity", attr(*attribute).c_str(),
                  text->c_str());
            return identity;
        }
        matrix[i] = static_cast<float>(*value);
    }
    return matrix;
}

std::optional<double> IioDevice::maxRaw(const std::string& channel) const {
    auto text = readString("scan_elements/" + channel + "_type");
    if (!text) return std::nullopt;
    char endianness[3] = {};
    char sign = 0;
    unsigned int realBits = 0, storageBits = 0;
    // [be|le]:[s|u]bits/storagebits[Xrepeat]>>shift
    if (sscanf(text->c_str(), "%2[bel]:%c%u/%u", endianness, &sign, &realBits, &storageBits) != 4 ||
        realBits == 0 || realBits > 64) {
        return std::nullopt;
    }
    return sign == 's' ? std::ldexp(1.0, realBits - 1) - 1 : std::ldexp(1.0, realBits) - 1;
}

}  // namespace aidl::android::hardware::sensors::cappu
