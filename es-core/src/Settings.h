//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  Settings.h
//
//  Functions to read from and write to the configuration file es_settings.xml.
//  The default values for the application settings are defined here as well.
//  This class is not thread safe.
//

#ifndef ES_CORE_SETTINGS_H
#define ES_CORE_SETTINGS_H

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

//	This is a singleton for storing settings.
class Settings
{
public:
    // The compiled type of one setting.
    enum class Type {
        Bool,
        Int,
        Float,
        String
    };

    // A type-tagged current or default value. `text` is used for Type::String only.
    struct Value {
        Type type {Type::Bool};
        bool boolean {false};
        int integer {0};
        float floating {0.0f};
        std::string text;
    };

    // One compiled setting and its type, for enumeration.
    struct Entry {
        std::string name;
        Type type {Type::Bool};
    };

    // One XML settings node in loadFile() application order, with both the raw attribute text and
    // the conversions loadFile() applies. Shared by loadFile() and the migration tool.
    struct XmlEntry {
        std::string name;
        Type type {Type::Bool};
        std::string value;
        bool boolValue {false};
        int intValue {0};
        float floatValue {0.0f};
        std::string stringValue;
    };

    // Installed by profile mode. While it is set, saveFile() never touches es_settings.xml and
    // returns the handler's result.
    using SaveHandler = std::function<bool()>;

    static Settings* getInstance();

    // zp2.4c: a profile-mode child receives its settings from the profile store, so the startup
    // read of es_settings.xml is skipped. es-app decides when to call this; es-core learns
    // nothing about profiles or the environment.
    static void skipInitialLoad();
    static bool initialLoadSkipped();

    void loadFile();
    bool saveFile();

    // Parses the flat es_settings.xml form and the <settings> root form in exactly loadFile()'s
    // order: root children first, then top-level nodes, each in document order.
    static bool parseXmlEntries(const std::string& bytes,
                                std::vector<XmlEntry>& entries,
                                std::string& error);
    void applyXmlEntry(const XmlEntry& entry);

    //	You will get a warning if you try a get on a key that is not already present.
    bool getBool(const std::string& name);
    bool getDefaultBool(const std::string& name);
    int getInt(const std::string& name);
    int getDefaultInt(const std::string& name);
    float getFloat(const std::string& name);
    float getDefaultFloat(const std::string& name);
    const std::string& getString(const std::string& name);
    const std::string& getDefaultString(const std::string& name);

    bool setBool(const std::string& name, bool value);
    bool setInt(const std::string& name, int value);
    bool setFloat(const std::string& name, float value);
    bool setString(const std::string& name, const std::string& value);

    // Profile mode. The handler replaces the settings file; without one, saveFile() is upstream.
    void setProfileSaveHandler(SaveHandler handler);
    void clearProfileSaveHandler();
    bool hasProfileSaveHandler() const;

    // Keys owned by the appliance policy or by the command line. Policy keys are applied over the
    // profile settings and never persisted; ephemeral keys keep their in-memory value and are
    // never loaded from or persisted to the profile store.
    void setPolicyKeys(std::set<std::string> keys);
    void setEphemeralKeys(std::set<std::string> keys);
    // While a settings menu saves, policy keys are read-only: a save lambda must not mutate an
    // enforced value or mark the settings dirty, even when it writes unconditionally. The guard
    // is scoped to the save loop and covers every setter.
    void beginPolicyWriteGuard();
    void endPolicyWriteGuard();
    void markEphemeral(const std::string& name);
    bool isPolicyKey(const std::string& name) const;
    bool isEphemeral(const std::string& name) const;

    // Restores every compiled setting that is neither skipped nor ephemeral to its compiled
    // default, discarding values the constructor loaded from es_settings.xml, and clears the
    // unsaved-changes flag. Keys that only came from the XML file are left untouched because they
    // are not compiled settings.
    void resetPersistableToDefaults();

    bool hasUnsavedChanges() const;
    void clearUnsavedChanges();

    // Enumeration and type-checked access, enough to build the canonical payload and to apply
    // stored rows without knowing any key's type in advance.
    std::vector<Entry> settingEntries() const;
    bool settingType(const std::string& name, Type& type) const;
    bool currentValue(const std::string& name, Value& value) const;
    bool defaultValue(const std::string& name, Value& value) const;
    // False when the name is not a compiled setting or the value's type does not match.
    bool setValue(const std::string& name, const Value& value);
    static bool isSkippedKey(const std::string& name);

private:
    Settings();

    //	Clear everything and load default values.
    void setDefaults();

    bool mWasChanged;
    static bool sSkipInitialLoad;

    // The compiled settings, recorded before loadFile() can add unknown names from the XML file.
    std::set<std::string> mRegisteredKeys;

    SaveHandler mProfileSaveHandler;
    std::set<std::string> mPolicyKeys;
    std::set<std::string> mEphemeralKeys;
    // Depth counter for nested saves; policy writes are rejected while it is non-zero.
    int mPolicyWriteGuard {0};

    // Pair of settings: default value, current value.
    std::map<std::string, std::pair<bool, bool>> mBoolMap;
    std::map<std::string, std::pair<int, int>> mIntMap;
    std::map<std::string, std::pair<float, float>> mFloatMap;
    std::map<std::string, std::pair<std::string, std::string>> mStringMap;
};

#endif // ES_CORE_SETTINGS_H
