/*
Copyright 2022 The Foedag team

GPL License

Copyright (c) 2022 The Open-Source FPGA Foundation

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#pragma once

#include "nlohmann_json/json.hpp"
#include "Utils/SerializationUtils.h"
#include "Utils/FileUtils.h"
#include "Utils/StringUtils.h"

#include <string>
#include <unordered_set>
#include <map>
#include <set>
#include <filesystem>
#include <optional>
#include <regex>
#include <memory>
#include <sstream>
#include <vector>

#include <QDebug>
// #include <iostream>

// #define DEBUG_ENABLE_PARANOIC_CHECK

namespace FOEDAG {

constexpr const char* FILES_INFO_PLACEHOLDER = "${FILES_INFO}";

class PostTaskFileRemover {
public:
  PostTaskFileRemover(const std::filesystem::path& path): m_path(path) {
    // if file was created by other task we do a backup
    if (std::filesystem::exists(path)) {
      //std::cout << "~~~ doing backup of" << m_path << std::endl;
      m_backup = path;
      m_backup += ".backup";
      FileUtils::moveFile(m_path, m_backup);
    }
  }

  ~PostTaskFileRemover() {
    apply();
  }

  void apply() {
    if (m_isApplied) {
      return;
    }

    // remove newaly generated file during the current task
    if (std::filesystem::exists(m_path)) {
      bool hasNotCommentedLined = false;
      for (std::string line: FileUtils::GetFileContentLines(m_path)) {
        line = StringUtils::trim(line);
        if (!StringUtils::startsWith(line, "#")) {
          hasNotCommentedLined = false;
        }
      }
      if (!hasNotCommentedLined) {
        //std::cout << "~~~ all lines are comments, remove" << m_path << std::endl;
        FileUtils::removeFile(m_path);
      } else {
        //std::cout << "~~~ despite not commented line detected, remove" << m_path << std::endl;
        FileUtils::removeFile(m_path);
      }
    }
    // restore backup
    if (std::filesystem::exists(m_backup)) {
      //std::cout << "~~~ restore backup" << m_backup << std::endl;
      FileUtils::moveFile(m_backup, m_path);
    }
    m_isApplied = true;
  }

private:
  bool m_isApplied = false;
  std::filesystem::path m_path;
  std::filesystem::path m_backup;
};

class ScriptRenderer {
  static std::filesystem::path s_projectPath;

public:
ScriptRenderer()=default;
  ScriptRenderer(const std::string& scriptTemplate)
  : m_scriptTemplate(scriptTemplate)
  {}

  static void setProjectPath(const std::filesystem::path& path) { s_projectPath = path; }

  void apply(const std::string& placeholder, const std::string& name) {
    m_parameters[placeholder] = name;
  }

  void applyFile(const std::string& placeholder, const std::filesystem::path& filePath, const std::string& mask = "") {
    m_filePathes.push_back(filePath);
    m_parameters[placeholder] = filePath.string();
    if (!mask.empty()) {
      m_maskedFiles[filePath.string()] = mask;
    }
  }

  void addFile(const std::filesystem::path& filePath) {
    m_filePathes.push_back(filePath);
  }

  bool hasErrors() const { return !m_errors.empty(); }

  std::vector<std::string> takeErrors() {
    std::vector<std::string> result;
    std::swap(m_errors, result);
    return result;
  }

  std::string render() {
    std::string script{m_scriptTemplate};

    for (const auto& [placeholder, value]: m_parameters) {
      checkPlaceholder(script, placeholder);
      std::string resolvedValue{value};
      if (m_isMaskingEnabled) {
        auto it = m_maskedFiles.find(value);
        if (it != m_maskedFiles.end()) {
          resolvedValue = it->second;
        }
      }

      script = StringUtils::replaceAll(script, placeholder, resolvedValue);
    }

    // Insert the required FILES_INFO_PLACEHOLDER if it is missing from the template.
    // Without it, incremental compilation may report an incorrect status.
    if (script.find(FILES_INFO_PLACEHOLDER) == std::string::npos) {
      script += "\n\n\n";
      script += "###################################################################";
      script += "# AUTO-GENERATED - DO NOT EDIT";
      script += "# Contains <relative-path> <MD5> pairs used to detect stale files.";
      script += "###################################################################";
      script += FILES_INFO_PLACEHOLDER;
      script += "###################################################################";
    }
    
    script = StringUtils::replaceAll(script, FILES_INFO_PLACEHOLDER, collectFileInfosStr(m_isMaskingEnabled));

    if (script.find("${") != std::string::npos) {
      std::unordered_set<std::string> varNames = StringUtils::findShellVariableNames(script);
      for (const std::string& varName: varNames) {
        m_errors.push_back("variable ${" + varName + "} is not parameterized in script");
      }
    }
    return script;
  }

  std::string calcHash() {
    m_isMaskingEnabled = true;
    std::string script = render();
    m_isMaskingEnabled = false;
    return FileUtils::calcHash(script);
  }

  // The script for the flow engine's key: no FILES_INFO block, whose hashes cover
  // the task's own outputs; the engine digests the declared files instead.
  std::string renderForEngine() const {
    std::string script{m_scriptTemplate};
    for (const auto& [placeholder, value]: m_parameters) {
      script = StringUtils::replaceAll(script, placeholder, value);
    }
    return StringUtils::replaceAll(script, FILES_INFO_PLACEHOLDER, "");
  }

  const std::vector<std::filesystem::path>& files() const { return m_filePathes; }
  const std::unordered_map<std::string, std::string>& maskedFiles() const { return m_maskedFiles; }

private:
  std::string m_scriptTemplate;
  std::vector<std::filesystem::path> m_filePathes;
  std::unordered_map<std::string, std::string> m_parameters;
  std::unordered_map<std::string, std::string> m_maskedFiles; // special case to mask variation of file
  std::string m_commentStr = "#";

  bool m_isMaskingEnabled = false;

  std::vector<std::string> m_errors;

  std::string collectFileInfosStr(bool applyMask) {
    std::string result;
    for (const std::filesystem::path& filePath: m_filePathes) {
      std::string name{filePath.string()};
      auto it = m_maskedFiles.find(name);
      if (applyMask) {
        if (it != m_maskedFiles.end()) {
          name = it->second; // use mask instead of path
        }
      }
      std::filesystem::path resolvedFilePath(filePath);
      bool exists = std::filesystem::exists(resolvedFilePath);
      if (!exists) {
        if (filePath.is_relative() && !s_projectPath.empty()) {
          resolvedFilePath = s_projectPath / filePath;
          exists = std::filesystem::exists(resolvedFilePath);
        }  
      }
      if (exists) {
        result += m_commentStr + " " + name + " " + FileUtils::calcFileContentHash(resolvedFilePath) + "\n";
      } else {
#ifdef DEBUG_ENABLE_PARANOIC_CHECK
        m_errors.push_back(resolvedFilePath.string() + " doesn't exist, cannot calc hash for it");
#endif // DEBUG_ENABLE_PARANOIC_CHECK
      }
    }

    return StringUtils::rtrim(result);
  }

  void checkPlaceholder(const std::string& script, const std::string& placeholder) {
#ifdef DEBUG_ENABLE_PARANOIC_CHECK
    if (script.find(placeholder) == std::string::npos) {
      m_errors.push_back("script doesn't contain required placeholder:" + placeholder);
    }
#endif // DEBUG_ENABLE_PARANOIC_CHECK
  }
};
using ScriptRendererPtr = std::shared_ptr<ScriptRenderer>;

constexpr const char* VPR_ARCH_FILE_MASK = "vpr_arch_file_mask";

struct MParameter {
  std::string name;
  std::string value;
};
struct DiffParameter: public MParameter {
  DiffParameter(const std::string& name, const std::string& fromValue, const std::string& toValue):
  MParameter{name, toValue}, 
  prevValue(fromValue) {

  }
  std::string prevValue;
};

struct DiffFile {
  std::string file;
  std::string criteria;
  std::string prevValue;
  std::string value;
};

struct DiffCommand {
public:
  const std::vector<MParameter>& addedParameters() const { return m_addedParameters; }
  const std::vector<MParameter>& removedParameters() const { return m_removedParameters; }
  const std::vector<DiffParameter>& changedParameters() const { return m_changedParameters; }
  const std::vector<DiffFile>& diffFiles() const { return m_diffFiles; }

  bool isEmpty() const { 
    return m_genericMsg.empty() &&
    m_addedParameters.empty() &&
    m_removedParameters.empty() &&
    m_changedParameters.empty() &&
    m_diffFiles.empty(); 
  }

  void addGenericMsg(const std::string& msg) { m_genericMsg.push_back(msg); }

  void addAddedParameter(const std::string& param, const std::string& value) {
    m_addedParameters.emplace_back(MParameter{param, value});
  }
  void addRemovedParameter(const std::string& param, const std::string& value) {
    m_removedParameters.emplace_back(MParameter{param, value});
  }
  void addChangedParameter(const std::string& param, const std::string& fromValue, const std::string& toValue) {
    m_changedParameters.emplace_back(DiffParameter{param, fromValue, toValue});
  }
  void addDiffFile(const std::string& file, const std::string& criteria, const std::string& prevValue, const std::string& newValue) {
    m_diffFiles.emplace_back(DiffFile{file, criteria, prevValue, newValue});
  }

  std::vector<std::string> messages() const {
    std::vector<std::string> messages;
    for (const std::string& msg: m_genericMsg) {
      messages.push_back(msg);
    }
    for (const MParameter& param: m_addedParameters) {
      if (param.value.empty()) {
        messages.push_back("new parameter has been added [" + param.name + "]");
      } else {
        messages.push_back("new parameter has been added [" + param.name + "]=" + param.value);
      }
    }
    for (const MParameter& param: m_removedParameters) {
      if (param.value.empty()) {
        messages.push_back("parameter [" + param.name + "] was deleted");
      } else {
        messages.push_back("parameter [" + param.name + "]=" + param.value + " was deleted");
      }
    }
    for (const DiffParameter& param: m_changedParameters) {
      messages.push_back("value for parameter [" + param.name + "], changed from [" + param.prevValue + "] to [" + param.value + "]");
    }
    for (const DiffFile& file: m_diffFiles) {
      messages.push_back("filepath [" + file.file + "], " + file.criteria + " changed from [" + file.prevValue + "] to [" + file.value + "]");
    }

    return messages;
  }

private:
  std::vector<std::string> m_genericMsg;
  std::vector<MParameter> m_addedParameters;
  std::vector<MParameter> m_removedParameters;
  std::vector<DiffParameter> m_changedParameters;
  std::vector<DiffFile> m_diffFiles;
};
using DiffCommandPtr = std::shared_ptr<DiffCommand>;

class FileIdentity {
public:
  FileIdentity()=default;
  FileIdentity(const std::filesystem::path& filePath, const std::string& mask, bool skipHashCheck)
  : m_filePath(filePath), m_mask(mask), m_skipHashCheck(skipHashCheck) {
    if (skipHashCheck) {
      m_modifiedDateTime = FileUtils::ModifiedTimeStr(filePath);
    } else {
      m_contentHash = FileUtils::calcFileContentHash(filePath);
      //std::cout << "FileIdentity()" << m_filePath.string() << m_contentHash << std::endl;
    }
  }

  void actualize() {
    if (!m_mask.empty() && !std::filesystem::exists(m_filePath)) {
      // because masked files is not something task execution could change, and mask files more play role of
      // secret files, they could be deleted from tmp, right the task execution is done. Actualization
      // hash and date time changes in this case doesn't make sense, and skipped.
      return;
    }
    if (m_skipHashCheck) {
      m_modifiedDateTime =  FileUtils::ModifiedTimeStr(m_filePath);
    } else {
      m_contentHash = FileUtils::calcFileContentHash(m_filePath);
    }
  }

  const std::filesystem::path& filePath() const { return m_filePath; }
  const std::string& mask() const { return m_mask; }

  const std::string& contentHash() const { return m_contentHash; }
  const std::string& modifiedDateTime() const { return m_modifiedDateTime; }

  bool compare(const FileIdentity& old, const DiffCommandPtr& diff) const {
    bool isDirty = false;
    
    bool hasHash = (!m_contentHash.empty() && !old.contentHash().empty());
    bool hasModDateTime = (!m_modifiedDateTime.empty() && !old.modifiedDateTime().empty());

    if (hasModDateTime) {
      if (m_modifiedDateTime != old.modifiedDateTime()) {
        diff->addDiffFile(m_mask.empty()? m_filePath.string(): m_mask, "datetime", old.modifiedDateTime(), m_modifiedDateTime);
        isDirty = true;
      }
    } 

    if (hasHash) {
      if (m_contentHash != old.contentHash()) {
        diff->addDiffFile(m_mask.empty()? m_filePath.string(): m_mask, "hash", old.contentHash(), contentHash());
        isDirty = true;
      }
    }

    if (!hasModDateTime && !hasHash) {
      diff->addDiffFile(m_mask.empty()? m_filePath.string(): m_mask, "no hash and no moddatetime", "", "");
      isDirty = true;
    }

    return !isDirty;
  }

private:
  friend void to_json(nlohmann::json& j, const FileIdentity& obj) {
    j = nlohmann::json{
      {"file_path", obj.m_filePath.string()},
      {"mask", obj.m_mask},
      {"modified_datetime", obj.m_modifiedDateTime},
      {"content_hash", obj.m_contentHash}
    };
  }

  friend void from_json(const nlohmann::json& j, FileIdentity& obj) {
    std::string pathStr;
    j.at("file_path").get_to(pathStr);
    obj.m_filePath = std::filesystem::path{pathStr};

    j.at("mask").get_to(obj.m_mask);
    j.at("modified_datetime").get_to(obj.m_modifiedDateTime);
    j.at("content_hash").get_to(obj.m_contentHash);
  }

  std::filesystem::path m_filePath;
  std::string m_mask;
  bool m_skipHashCheck = false;
  std::string m_modifiedDateTime;
  std::string m_contentHash;
};
using FileIdentityPtr = std::shared_ptr<FileIdentity>;


class FilesIdentityCache {
public:
  static FilesIdentityCache& instance() {
    static FilesIdentityCache inst;
    return inst;
  }

  bool isEnabled() const { return m_isEnabled; }

  void enable() {
    m_isEnabled = true;
  }
  void disable() {
    m_isEnabled = false;
    clear();
  }

  const FileIdentityPtr& get(const std::filesystem::path& filePath, const std::string& mask, bool skipHashCheck) {
    std::string key = mask.empty()? filePath.string(): mask;
    if (auto it = m_data.find(key); it == m_data.end()) {
      // if no element has found, we create new one
      m_data[key] = std::make_shared<FileIdentity>(filePath, mask, skipHashCheck);
    }
    return m_data[key];
  }

private:
  FilesIdentityCache()=default;

  bool m_isEnabled = false;
  std::map<std::string, FileIdentityPtr> m_data;

  void clear() {
    m_data.clear();
  }
};

class CompilationFilesScopedSession {
public:
CompilationFilesScopedSession() {
  FilesIdentityCache::instance().enable();
}

~CompilationFilesScopedSession() noexcept {
  FilesIdentityCache::instance().disable();
}

// non-copiable
CompilationFilesScopedSession(const CompilationFilesScopedSession&) = delete;
CompilationFilesScopedSession& operator=(const CompilationFilesScopedSession&) = delete;
CompilationFilesScopedSession(CompilationFilesScopedSession&&) = delete;
CompilationFilesScopedSession& operator=(CompilationFilesScopedSession&&) = delete;
};

class CommandWrapper {
  static std::filesystem::path s_projectPath;
  static std::unordered_set<std::string> s_bigFilesSet;
  static bool s_enableLog;

public:
  CommandWrapper()=default;
  
  CommandWrapper(const std::string& command) {
    append(command);
  }

  void actualize() {
    if (m_scriptRenderer) {
      m_scriptHash = m_scriptRenderer->calcHash();
    }
    for (auto& [id, file]: m_files) {
      file->actualize();
    }
  }

  static void setProjectPath(const std::filesystem::path& path) { s_projectPath = path; }
  static const std::filesystem::path& projectPath() { return s_projectPath; }
  static void addBigFileName(const std::string& fileName) { s_bigFilesSet.insert(fileName); }

  // Developer toggle for verbose CommandWrapper debug logging. Enabled once at
  // startup from the AURORA_INCR_COMPILATOR_LOG environment variable (see
  // TaskCompilationStateManager), so debugging can be turned on at runtime
  // without recompiling the app.
  static void setLogEnabled(bool enabled) { s_enableLog = enabled; }
  static bool isLogEnabled() { return s_enableLog; }

  DiffCommandPtr collectDiff(const CommandWrapper& old) {
    DiffCommandPtr diff = std::make_shared<DiffCommand>();
    compareArguments(old.arguments(), arguments(), diff);
    compareFiles(old.files(), files(), diff);
    if (old.scriptHash() != scriptHash()) {
      diff->addGenericMsg("hashes of scripts are different");
    }
    return diff;
  }

  bool isEmpty() const { return m_string.empty(); }

  const std::string& string() const { return m_string; }
  const std::unordered_map<std::string, FileIdentityPtr>& files() const { return m_files; }
  const std::unordered_map<std::string, std::string>& arguments() const { return m_arguments; }

  void setScriptRenderer(const ScriptRendererPtr& scriptRenderer) { 
    m_scriptRenderer = scriptRenderer; 
    m_scriptHash = scriptRenderer->calcHash();
  }

  const std::string& scriptHash() const { return m_scriptHash; }

  // The flow engine's describe form (aurora2 docs/specs/aurora-flow-engine §1.2.6):
  // ordered arguments, every path argument whether or not it exists, and digests
  // the host computes for decrypted or key-protected files. Never serialized.
  const std::vector<std::string>& argv() const { return m_argv; }
  const std::vector<std::filesystem::path>& declaredPaths() const { return m_declaredPaths; }
  // Inputs used if they exist: which candidate exists, and its content, are keyed.
  using Probe = std::pair<std::string, std::vector<std::filesystem::path>>;
  const std::vector<Probe>& probes() const { return m_probes; }
  void addProbe(const std::string& role, const std::vector<std::filesystem::path>& candidates) {
    m_probes.emplace_back(role, candidates);
  }
  const std::map<std::string, std::string>& temps() const { return m_temps; }
  const std::map<std::string, std::string>& hostDigests() const { return m_hostDigests; }
  const std::vector<std::filesystem::path>& keyPaths() const { return m_keyPaths; }
  const ScriptRendererPtr& scriptRenderer() const { return m_scriptRenderer; }
  const std::string& scriptName() const { return m_scriptName; }

  void setScriptName(const std::string& name) { m_scriptName = name; }
  // `digest` is "sha256:<hex>"; the engine uses it instead of reading `path`.
  void setHostDigest(const std::filesystem::path& path, const std::string& digest) {
    m_hostDigests[path.string()] = digest;
  }
  void addKeyPath(const std::filesystem::path& path) { m_keyPaths.push_back(path); }
  // An input the tool reads that no argv token names (a script's data file, say).
  void declarePath(const std::filesystem::path& file, const std::string& mask = "") {
    m_declaredPaths.push_back(file);
    if (!mask.empty()) {
      m_temps[file.string()] = mask;
    }
  }
  // An input no argument names whose changes must still rerun the task.
  void addInputFile(const std::filesystem::path& file) { handlePath(file, ""); }
  // A per-process path an argument names that is neither an input nor an output:
  // the engine sees only its mask, so the key does not change between processes.
  void maskTemp(const std::filesystem::path& file, const std::string& mask) {
    m_temps[file.string()] = mask;
  }

  void append(const std::string& parameter, const std::string& value = "") {
    appendArgument(parameter, value);
  }

  void appendPath(const std::string& filePath)=delete;
  void appendPath(const std::filesystem::path& file, const std::string& mask = "") {
    appendArgument(file.string(), "", mask, /*paramIsPath*/ true);
    handlePath(file, mask);
  }
  void appendPath(const std::string& parameter, const std::string& file)=delete;
  void appendPath(const std::string& parameter, const std::filesystem::path& file, const std::string& mask = "") {
    appendArgument(parameter, file.string(), mask);
    handlePath(file, mask);
  }

  // Drops every "--flag [values...]" group whose flag is in `flags`. A group runs
  // up to the next token that starts with "--", so a flag with no value or with
  // several values goes whole. Appends each dropped group, as text, to `dropped`.
  static std::vector<std::string> removeOptionGroups(const std::vector<std::string>& tokens,
                                                     const std::set<std::string>& flags,
                                                     std::vector<std::string>* dropped = nullptr) {
    std::vector<std::string> kept;
    for (size_t i = 0; i < tokens.size();) {
      if (flags.count(tokens[i]) == 0) {
        kept.push_back(tokens[i++]);
        continue;
      }
      std::string group = tokens[i++];
      while (i < tokens.size() && tokens[i].rfind("--", 0) != 0) {
        group += ' ' + tokens[i++];
      }
      if (dropped) {
        dropped->push_back(group);
      }
    }
    return kept;
  }

  // removeOptionGroups() on this command, its argv and its string alike; returns
  // the dropped groups. Files a dropped group named stay declared, so the
  // incremental checks see one input too many, never one too few.
  std::vector<std::string> removeOptions(const std::set<std::string>& flags) {
    std::vector<std::string> dropped;
    std::vector<std::string> words;
    std::istringstream stream(m_string);
    for (std::string word; stream >> word;) {
      words.push_back(word);
    }
    std::vector<std::string> kept = removeOptionGroups(words, flags, &dropped);
    if (dropped.empty()) {
      return dropped;  // leave the command as it was
    }
    m_string = StringUtils::join(kept, " ");
    m_argv = removeOptionGroups(m_argv, flags);
    for (const std::string& flag : flags) {
      m_arguments.erase(flag);
    }
    return dropped;
  }

  void prepend(const std::string& parameter, const std::string& value = "") {
    prependArgument(parameter, value);
  }
  
  void prependFile(const std::string& file)=delete;
  void prependFile(const std::filesystem::path& file, const std::string& mask = "") {
    prependArgument(file.string(), "", mask, /*paramIsPath*/ true);
    handlePath(file, mask);
  }

  void prependFile(const std::string& parameter, const std::string& file)=delete;
  void prependFile(const std::string& parameter, const std::filesystem::path& file, const std::string& mask) {
    prependArgument(parameter, file.string(), mask);
    handlePath(file, mask);
  }

private:
  std::unordered_map<std::string, std::string> m_arguments;
  std::unordered_map<std::string, FileIdentityPtr> m_files;
  ScriptRendererPtr m_scriptRenderer;
  std::string m_scriptHash;
  std::string m_string;

  std::vector<std::string> m_argv;
  std::vector<std::filesystem::path> m_declaredPaths;
  std::vector<Probe> m_probes;
  std::map<std::string, std::string> m_temps;  // path -> role (its mask)
  std::map<std::string, std::string> m_hostDigests;
  std::vector<std::filesystem::path> m_keyPaths;
  std::string m_scriptName;

  friend void to_json(nlohmann::json& j, const CommandWrapper& obj) {
    j = nlohmann::json{
      {"arguments", obj.m_arguments},
      {"files", obj.m_files},
      {"string", obj.m_string},
      {"script_hash", obj.m_scriptHash}
    };
    // note we don't care about m_scriptRenderer serialization, because we needed only cache from it.
    // m_scriptRenderer is used only during CommandWrapper lifetime, when we need re-render the script after 
    // command execution is done with success
  }

  friend void from_json(const nlohmann::json& j, CommandWrapper& obj) {
    j.at("arguments").get_to(obj.m_arguments);
    j.at("files").get_to(obj.m_files);
    j.at("string").get_to(obj.m_string);
    j.at("script_hash").get_to(obj.m_scriptHash);
    // note we don't care about m_scriptRenderer serialization, because we needed only cache from it.
    // m_scriptRenderer is used only during CommandWrapper lifetime, when we need re-render the script after 
    // command execution is done with success
  }

  // One argv token per word of `param` (it may hold several options), unless it
  // is a path; a value is always one token.
  static std::vector<std::string> tokens(const std::string& param, const std::string& val, bool paramIsPath) {
    std::vector<std::string> result;
    if (paramIsPath) {
      result.push_back(param);
    } else {
      std::istringstream words(param);
      for (std::string word; words >> word;) {
        result.push_back(word);
      }
    }
    if (!val.empty()) {
      result.push_back(val);
    }
    return result;
  }

  void appendArgument(const std::string& param, const std::string& val, const std::string& mask = "", bool paramIsPath = false) {
    handleArgument(param, val, mask);
    for (std::string& token: tokens(param, val, paramIsPath)) {
      m_argv.push_back(std::move(token));
    }
    if (!m_string.empty() && m_string.back() != ' ') {
      m_string += ' ';
    }
    m_string += param;
    if (!val.empty()) {
      m_string += ' ' + val;
    }
  }

  void prependArgument(const std::string& param, const std::string& val, const std::string& mask = "", bool paramIsPath = false) {
    handleArgument(param, val, mask);
    std::vector<std::string> front = tokens(param, val, paramIsPath);
    m_argv.insert(m_argv.begin(), front.begin(), front.end());
    std::string arg{param};
    if (!val.empty()) {
      arg += ' ' + val;
    }
    if (!m_string.empty() && m_string.front() != ' ') {
        m_string = arg + ' ' + m_string;
    } else {
        m_string = arg + m_string;
    }
  }

  void handleArgument(const std::string& param, const std::string& val, const std::string& mask) {
    if (mask.empty()) {
      m_arguments[param] = val;
    } else {
      if (val.empty()) {
        //then we mask param 
        m_arguments[mask] = val;
      } else {
        // we mask value of param
        m_arguments[param] = mask;
      }
    }
  }

  void resolveProjectRelativePath(std::filesystem::path& path) {
    if (path.is_relative() && !s_projectPath.empty()) {
      path = s_projectPath / path;
    }
  }

  void handlePath(const std::filesystem::path& file, const std::string& mask) {
    m_declaredPaths.push_back(file);
    if (!mask.empty()) {
      m_temps[file.string()] = mask;
    }
    std::filesystem::path resolvedPath(file);
    resolveProjectRelativePath(resolvedPath);

    if (!std::filesystem::exists(resolvedPath)) {
      return;
    }

    if (std::filesystem::is_directory(resolvedPath)) {
      handeDir(resolvedPath);
    } else {
      handleFile(resolvedPath, mask);
    }
  }

  void handeDir(const std::filesystem::path& dir) {
    if (isLogEnabled()) {
      qInfo() << "commandwrapper::handleDir" << dir.string().c_str();
    }

    std::vector<std::filesystem::path> files = FileUtils::FindAbsoluteFilePathsRecursively(dir);
    for (const auto& file: files) {
      handleFile(file);
    }
  }

  void handleFile(const std::filesystem::path& file, const std::string& mask = "") {
    if (isLogEnabled()) {
      qInfo() << "commandwrapper::handleFile" << file.string().c_str();
    }

    bool skipHashCheck = false;
    auto it = s_bigFilesSet.find(file.filename().string());
    if (it != s_bigFilesSet.end()) {
      skipHashCheck = true;
    }
    if (file.extension() == ".bin") {
      skipHashCheck = true; // calc md5 sum for big bin files takes a lot of time
    }

    std::string key = mask.empty()? file.string(): mask;
    if (FilesIdentityCache::instance().isEnabled()) {
      m_files[key] = FilesIdentityCache::instance().get(file, mask, skipHashCheck);
    } else {
      m_files[key] = std::make_shared<FileIdentity>(file, mask, skipHashCheck);
    }
  }

  void compareArguments(
    const std::unordered_map<std::string, std::string>& argsOld, 
    const std::unordered_map<std::string, std::string>& argsNew, 
    const DiffCommandPtr& diff) const 
  {
    for (const auto& [keyNew, valNew]: argsNew) {
      auto itOld = argsOld.find(keyNew);
      if (itOld != argsOld.end()) {
        // detect changed parameters
        const std::string& valOld = itOld->second;
        if (valNew != valOld) {
          diff->addChangedParameter(keyNew, valOld, valNew);
        }
      } else {
        // detect added parameters
        diff->addAddedParameter(keyNew, valNew);
      }
    }

    // detect deleted parameters
    for (const auto& [keyOld, valOld]: argsOld) {
      auto itNew = argsNew.find(keyOld);
      if (itNew == argsNew.end()) {
        diff->addRemovedParameter(keyOld, valOld);
      }
    }
  }

  void compareFiles(
    const std::unordered_map<std::string, FileIdentityPtr>& filesOld, 
    const std::unordered_map<std::string, FileIdentityPtr>& filesNew, 
    const DiffCommandPtr& diff) 
  {
    for (const auto& [keyNew, fileIdentityNew]: filesNew) {
      auto itOld = filesOld.find(keyNew);
      if (itOld != filesOld.end()) {
        const FileIdentityPtr& fileIdentityOld = itOld->second;
        fileIdentityNew->compare(*fileIdentityOld.get(), diff);
      } else {
        diff->addGenericMsg("unable to find " + keyNew + " among old files to check");
      }
    }
  }
};
using CommandWrapperPtr = std::shared_ptr<CommandWrapper>;

}  // namespace FOEDAG
