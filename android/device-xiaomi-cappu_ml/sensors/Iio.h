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
 * IIO devices through sysfs, as Documentation/ABI/testing/sysfs-bus-iio describes them:
 * the device directory under /sys/bus/iio/devices, its "name", the channel attributes
 * (<type>_<axis>_raw with _scale and _offset, or the processed _input), the
 * _available lists, and the mount matrix.
 */

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <android-base/unique_fd.h>

namespace aidl::android::hardware::sensors::cappu {

// A sysfs attribute that is read again and again: the file stays open and every read
// starts at offset 0, which makes sysfs call the driver's show() again.
class SysfsValue {
  public:
    SysfsValue() = default;
    explicit SysfsValue(const std::string& path);

    bool isOpen() const { return mFd.ok(); }
    const std::string& path() const { return mPath; }
    std::optional<double> read() const;

  private:
    std::string mPath;
    ::android::base::unique_fd mFd;
};

// One value of an "_available" list: the number, and the text the driver printed for
// it, which is what is written back (the drivers parse fixed-point text).
struct AvailableValue {
    double value;
    std::string text;
};

// A 3x3 rotation in the layout of the "mount-matrix" property and of the sysfs
// attribute: rows of the matrix that takes the chip's axes to the device's,
// x' = m[0] x + m[1] y + m[2] z and so on (Documentation/devicetree/bindings/iio/
// mount-matrix.txt).
using MountMatrix = std::array<float, 9>;

class IioDevice {
  public:
    // The IIO device whose "name" is one of the given names. A driver that names its
    // IIO device after the bus address when it comes from the device tree (ak8975: "the
    // ABI" keeps dev_name() there) is found by the name of its parent device, the I2C
    // client, which is the chip's name in either case.
    static std::optional<IioDevice> find(const std::vector<std::string>& names);

    const std::string& dir() const { return mDir; }
    const std::string& name() const { return mName; }
    std::string attr(const std::string& attribute) const { return mDir + "/" + attribute; }
    bool has(const std::string& attribute) const;

    std::optional<std::string> readString(const std::string& attribute) const;
    std::optional<double> readNumber(const std::string& attribute) const;
    bool write(const std::string& attribute, const std::string& value) const;

    // The first of the attributes that exists, or nothing.
    std::optional<std::string> firstOf(const std::vector<std::string>& attributes) const;

    // "<prefix>_available" style lists, sorted by value.
    std::vector<AvailableValue> readAvailable(const std::string& attribute) const;

    // in_<type>_mount_matrix, else the device-wide in_mount_matrix or mount_matrix
    // (bmi160 and ak8975 share one matrix between their channel types: IIO_SHARED_BY_DIR
    // makes it "in_mount_matrix"). The identity when the driver has none.
    MountMatrix mountMatrix(const std::string& type) const;

    // Largest raw value of a channel, from scan_elements/<channel>_type ("le:s16/16>>0");
    // nothing if the device has no buffer description for it.
    std::optional<double> maxRaw(const std::string& channel) const;

  private:
    IioDevice(std::string dir, std::string name) : mDir(std::move(dir)), mName(std::move(name)) {}

    std::string mDir;
    std::string mName;
};

}  // namespace aidl::android::hardware::sensors::cappu
