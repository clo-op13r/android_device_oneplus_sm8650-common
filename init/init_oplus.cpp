/*
 * Copyright (C) 2022-2025 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/properties.h>
#include <android-base/strings.h>

#include <fs_mgr.h>

#include <string>
#include <unordered_map>

namespace android {
namespace init {
uint32_t InitPropertySet(const std::string& name, const std::string& value);
}  // namespace init
}  // namespace android

using android::base::GetProperty;
using android::base::ParseInt;
using android::base::ReadFileToString;
using android::base::Split;
using android::base::Trim;
using android::fs_mgr::GetKernelCmdline;
using android::init::InitPropertySet;

namespace {
constexpr const char* kCmdlineRegion = "oplus_region";
constexpr const char* kCmdlinePrjName = "oplusboot.prjname";

const std::unordered_map<int, std::string> kRegionMap = {
        {27, "IN"},
        {68, "EU"},
        {151, "CN"},
        {161, "NA"},
        {167, "ROW"},
};

void LoadRegionalProps(const std::string& prjname, const std::string& revision) {
    if (prjname.empty() || revision.empty()) {
        return;
    }

    const std::string path = "/odm/etc/" + prjname + "/build." + revision + ".prop";
    std::string content;
    if (!ReadFileToString(path, &content)) {
        LOG(WARNING) << "Regional prop file not found: " << path;
        return;
    }

    for (const auto& raw_line : Split(content, "\n")) {
        std::string line = Trim(raw_line);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        auto sep = line.find('=');
        if (sep == std::string::npos || sep == 0) {
            continue;
        }
        std::string key = Trim(line.substr(0, sep));
        std::string value = Trim(line.substr(sep + 1));
        if (!key.empty()) {
            InitPropertySet(key, value);
        }
    }
}
}  // anonymous namespace

/*
 * Only for read-only properties. Properties that can be wrote to more
 * than once should be set in a typical init script (e.g. init.oplus.hw.rc)
 * after the original property has been set.
 */
void vendor_load_properties() {
    std::string buf;
    if (!GetKernelCmdline(kCmdlineRegion, &buf)) {
        LOG(ERROR) << kCmdlineRegion << " not found in /proc/cmdline";
        return;
    }

    int region_id;
    if (!ParseInt(buf, &region_id)) {
        LOG(ERROR) << "Region ID [" << buf << "] is invalid";
        return;
    }

    std::string prjname;
    if (!GetKernelCmdline(kCmdlinePrjName, &prjname)) {
        prjname = GetProperty("ro.boot.prjname", "");
    }

    std::string revision;
    if (region_id != 0) {
        auto it = kRegionMap.find(region_id);
        if (it == kRegionMap.end()) {
            LOG(ERROR) << "Unexpected region ID: " << region_id;
        } else {
            revision = it->second;
        }
    } else if (!prjname.empty()) {
        int prj_id;
        if (!ParseInt(prjname, &prj_id)) {
            LOG(ERROR) << "Project ID [" << prjname << "] is invalid";
            return;
        }

        switch (prj_id) {
            case 23926:
            case 23927:
                revision = "CN";
                break;
            case 23976:
            case 23978:
                revision = "GLO";
                break;
            default:
                LOG(ERROR) << "Unexpected project ID: " << prj_id;
                break;
        }
    }

    if (!revision.empty()) {
        InitPropertySet("ro.boot.hardware.revision", revision);
        LoadRegionalProps(prjname, revision);
    }
}
