// Telim — multi-account registry. See accounts.h.

#include "data/accounts.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "json.h"

namespace telim::accounts {

namespace {

std::string homeDir() {
    const char *home = std::getenv("HOME");
    if (home && *home) return home;
    return "/tmp";
}

std::string defaultConfigDir() { return homeDir() + "/.config/telim"; }
std::string defaultBaseDir() { return homeDir() + "/.local/share/telim"; }

int64_t nowSeconds() { return (int64_t)std::time(nullptr); }

}  // namespace

int accountLimit(bool activeIsPremium) {
    return activeIsPremium ? kAccountLimitPremium : kAccountLimitFree;
}

std::string accountDataDirFor(const std::string &baseDir,
                              const std::string &id) {
    return baseDir + "/accounts/" + id;
}

AccountManager::AccountManager(const std::string &configDir,
                               const std::string &baseDir)
    : configDir_(configDir.empty() ? defaultConfigDir() : configDir),
      baseDir_(baseDir.empty() ? defaultBaseDir() : baseDir) {}

std::string AccountManager::configPath() const {
    return configDir_ + "/accounts.json";
}

void AccountManager::load() {
    accounts_.clear();
    activeId_.clear();
    std::ifstream in(configPath());
    if (!in) return;
    std::stringstream ss;
    ss << in.rdbuf();
    Json root;
    if (!telim::jsonParse(ss.str(), root) || !root.isObject()) return;
    if (const Json *a = root.find("active")) activeId_ = a->asString();
    const Json *list = root.find("accounts");
    if (!list || !list->isArray()) return;
    for (const Json &item : list->arr) {
        if (!item.isObject()) continue;
        Account acc;
        if (const Json *v = item.find("id")) acc.id = v->asString();
        if (const Json *v = item.find("label")) acc.label = v->asString();
        if (const Json *v = item.find("data_dir")) acc.dataDir = v->asString();
        if (const Json *v = item.find("created_at"))
            acc.createdAt = v->asInt();
        if (acc.id.empty() || acc.dataDir.empty()) continue;
        accounts_.push_back(acc);
    }
    // The active id must name a known account; otherwise fall back to
    // the first account (a hand-edited file must not strand the app).
    if (!activeId_.empty() && !account(activeId_)) activeId_.clear();
    if (activeId_.empty() && !accounts_.empty()) activeId_ = accounts_.front().id;
}

void AccountManager::save() const {
    std::error_code ec;
    std::filesystem::create_directories(configDir_, ec);
    Json root = Json::makeObj();
    root.set("active", Json::makeStr(activeId_));
    Json list = Json::makeArr();
    for (const Account &acc : accounts_) {
        Json item = Json::makeObj();
        item.set("id", Json::makeStr(acc.id));
        item.set("label", Json::makeStr(acc.label));
        item.set("data_dir", Json::makeStr(acc.dataDir));
        item.set("created_at", Json::makeInt(acc.createdAt));
        list.push(item);
    }
    root.set("accounts", list);
    std::ofstream out(configPath(), std::ios::trunc);
    if (out) out << root.dump() << "\n";
}

const Account *AccountManager::account(const std::string &id) const {
    for (const Account &a : accounts_)
        if (a.id == id) return &a;
    return nullptr;
}

const Account *AccountManager::active() const {
    if (activeId_.empty()) return nullptr;
    return account(activeId_);
}

bool AccountManager::setActive(const std::string &id) {
    if (!account(id)) return false;
    activeId_ = id;
    save();
    return true;
}

bool AccountManager::canAdd(bool activeIsPremium) const {
    return (int)accounts_.size() < accountLimit(activeIsPremium);
}

std::string AccountManager::nextId() const {
    int n = 1;
    for (;; n++) {
        std::string cand = "acc" + std::to_string(n);
        if (!account(cand)) return cand;
    }
}

const Account *AccountManager::add(const std::string &label,
                                   bool activeIsPremium) {
    // Enforce the same reactive limit canAdd() reports: 3, or 6 when
    // the active account is Premium.
    if ((int)accounts_.size() >= accountLimit(activeIsPremium))
        return nullptr;
    Account acc;
    acc.id = nextId();
    acc.label = label;
    acc.dataDir = accountDataDirFor(baseDir_, acc.id);
    acc.createdAt = nowSeconds();
    accounts_.push_back(acc);
    activeId_ = acc.id;
    save();
    return &accounts_.back();
}

bool AccountManager::remove(const std::string &id,
                            std::string *removedDataDir) {
    if (id == activeId_) return false;
    for (size_t i = 0; i < accounts_.size(); i++) {
        if (accounts_[i].id != id) continue;
        if (removedDataDir) *removedDataDir = accounts_[i].dataDir;
        accounts_.erase(accounts_.begin() + (int)i);
        save();
        return true;
    }
    return false;
}

void AccountManager::updateLabel(const std::string &id,
                                 const std::string &label) {
    for (Account &a : accounts_) {
        if (a.id == id) {
            a.label = label;
            save();
            return;
        }
    }
}

void AccountManager::adoptLegacyDir(const std::string &legacyDataDir) {
    if (!accounts_.empty()) return;
    if (legacyDataDir.empty()) return;
    Account acc;
    acc.id = "acc1";
    acc.label = "";
    acc.dataDir = legacyDataDir;
    acc.createdAt = nowSeconds();
    accounts_.push_back(acc);
    activeId_ = acc.id;
    save();
}

}  // namespace telim::accounts
