// Preferencias de la persona (tema, nombres de acordes, panel): comunes a todas las instancias,
// fuera del proyecto del DAW.
#pragma once
#include <juce_data_structures/juce_data_structures.h>

#include <map>
#include <mutex>

namespace pipoapp {

enum class ThemeChoice { system = 0, light, dark };

class Preferences {
public:
    explicit Preferences(const juce::File& folder) : file_(shared(folder.getChildFile("preferencias.xml"))) {}

    int get(const char* key, int fallback) const { return file_->getIntValue(key, fallback); }
    void set(const char* key, int value) {
        file_->setValue(key, value);
        file_->saveIfNeeded();
    }
    ThemeChoice theme() const { return static_cast<ThemeChoice>(juce::jlimit(0, 2, get("tema", 0))); }
    void setTheme(ThemeChoice t) { set("tema", static_cast<int>(t)); }

private:
    // Un solo objeto por archivo en todo el proceso.
    static std::shared_ptr<juce::PropertiesFile> shared(const juce::File& file) {
        static std::mutex mutex;
        static std::map<juce::String, std::weak_ptr<juce::PropertiesFile>> open;
        const std::lock_guard lock(mutex);
        auto& slot = open[file.getFullPathName()];
        if (auto existing = slot.lock()) return existing;
        juce::PropertiesFile::Options options;
        auto made = std::make_shared<juce::PropertiesFile>(file, options);
        slot = made;
        return made;
    }
    std::shared_ptr<juce::PropertiesFile> file_;
};

} // namespace pipoapp
