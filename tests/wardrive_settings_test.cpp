// SPDX-License-Identifier: AGPL-3.0-only
#include "base_model.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

int main() {
    char path[] = "/tmp/marauder-wardrive-XXXXXX";
    const auto* root = mkdtemp(path);
    assert(root && setenv("XDG_CONFIG_HOME", root, 1) == 0);
    {
        model::BaseModel settings;
        assert(settings.wardrive_dwell_ms() == 650);
        assert(!settings.wardrive_smart_weighting());
        assert(settings.wardrive_priority() == 0);
        assert(settings.wardrive_all_idle_adapters());
        assert(settings.wardrive_mode() == model::WardriveMode::Auto);
        assert(settings.wardrive_link_id().empty());
        assert(!settings.cluster_encryption());
        assert(model::store_credential(model::Credential::ClusterKey, "test-c5-key"));
        assert(model::credential_saved(model::Credential::ClusterKey));
        assert(model::load_credential(model::Credential::ClusterKey) == "test-c5-key");
        struct stat key_info{};
        const auto key_path = std::filesystem::path(root) /
                              "marauder-cardputerzero/cluster-shared-key";
        assert(stat(key_path.c_str(), &key_info) == 0 && (key_info.st_mode & 0777) == 0600);
        assert(settings.set_cluster_encryption(true));
        assert(settings.cycle_wardrive_dwell() && settings.wardrive_dwell_ms() == 300);
        assert(settings.toggle_wardrive_smart_weighting() && settings.wardrive_smart_weighting());
        assert(settings.cycle_wardrive_priority() && settings.wardrive_priority() == 1);
        assert(settings.cycle_wardrive_adapters() && !settings.wardrive_all_idle_adapters());
        assert(settings.cycle_wardrive_mode() && settings.wardrive_mode() == model::WardriveMode::Local);
        assert(settings.cycle_wardrive_mode() && settings.wardrive_mode() == model::WardriveMode::Cluster);
        assert(settings.set_wardrive_link_id("usb:radio-b"));
        assert(!settings.set_wardrive_link_id("ifindex:2"));
        assert(settings.set_monitor_preference("usb:radio-a", true));
        assert(settings.set_monitor_preference("usb:radio-b", true));
        assert(!settings.set_monitor_preference("ifindex:2", true));
    }
    {
        model::BaseModel reopened;
        assert(reopened.wardrive_dwell_ms() == 300);
        assert(reopened.wardrive_smart_weighting());
        assert(reopened.toggle_wardrive_smart_weighting() && !reopened.wardrive_smart_weighting());
        assert(reopened.wardrive_priority() == 1);
        assert(!reopened.wardrive_all_idle_adapters());
        assert(reopened.wardrive_mode() == model::WardriveMode::Cluster);
        assert(reopened.wardrive_link_id() == "usb:radio-b");
        assert(reopened.cluster_encryption());
        assert(reopened.set_cluster_encryption(false));
        assert(model::store_credential(model::Credential::ClusterKey, ""));
        assert(!model::credential_saved(model::Credential::ClusterKey));
        assert(reopened.monitor_preferences().size() == 2);
        assert(reopened.set_monitor_preference("usb:radio-a", false));
    }
    assert(model::BaseModel{}.monitor_preferences().count("usb:radio-b") == 1);
    std::filesystem::remove_all(root);
}
