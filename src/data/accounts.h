// Telim — multi-account registry (main-session.md §5.1/§6).
//
// Behaviour reference: tdesktop `main/main_domain.*` + `main/main_account.*`
// as documented in ~/workspace/analysis/tdesktop-review/main-session.md
// (own words; no tdesktop code copied, tdesktop is GPLv3). What the note
// establishes and this module follows:
//   * One TDLib client instance per account — TDLib is per-account
//     state, there is no "activate account" call; switching is Telim-side
//     client/session management. Each account therefore gets its OWN
//     TDLib data directory; the registry only maps local ids to dirs.
//   * The account limit is reactive: 3 accounts, 6 when the active
//     account is Premium (the limit rises when Premium arrives — it must
//     be re-evaluated on premium changes, not checked once at add time).
//     accountLimit() takes the current premium flag for exactly that
//     reason; the caller passes Session::isPremium() at add time.
//   * Per-account persisted flags (SessionSettings) live in each
//     account's own store; this registry holds only identity + dir.
//
// What this module does NOT do (caller-owned, in main.cpp): starting /
// stopping the TdClient, clearing the Session, reloading dialogs /
// history, the tray per-account menu, the login flow for a new account.
// Removing an account deletes only its LOCAL data dir (after the client
// is stopped); the server-side session is ended by the user via
// Settings → Active sessions → Terminate, or expires on its own — the
// registry never claims otherwise.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace telim::accounts {

// Max accounts: 3, or 6 when the active account is Premium
// (main-session.md §5.1).
constexpr int kAccountLimitFree = 3;
constexpr int kAccountLimitPremium = 6;

// The limit for the CURRENT premium state of the active account.
// Re-evaluate at add time — never cache the limit.
int accountLimit(bool activeIsPremium);

// Per-account TDLib data dir: <baseDir>/accounts/<id>/ .
// The FIRST (legacy) account keeps the pre-multi-account dir itself
// (see AccountManager::adoptLegacyDir), so an existing session is
// never moved.
std::string accountDataDirFor(const std::string &baseDir,
                              const std::string &id);

struct Account {
    std::string id;       // stable local id, e.g. "acc1"
    std::string label;    // display name / phone, "" until known
    std::string dataDir;  // per-account TDLib database dir
    int64_t createdAt = 0;  // unix seconds
};

// Registry persisted as JSON in <configDir>/accounts.json:
//   {"active":"acc1","accounts":[{"id":…,"label":…,"data_dir":…,
//                                 "created_at":…}, …]}
// configDir defaults to ~/.config/telim; baseDir (the parent of the
// per-account data dirs) defaults to ~/.local/share/telim — the same
// parent defaultDataDir() uses. Both are overridable (tests, and
// TELIM_DATA_DIR flows through defaultDataDir at the call site).
class AccountManager {
public:
    AccountManager(const std::string &configDir = "",
                   const std::string &baseDir = "");
    void load();
    void save() const;

    const std::vector<Account> &accounts() const { return accounts_; }
    const Account *account(const std::string &id) const;
    const Account *active() const;
    std::string activeId() const { return activeId_; }
    // false when the id is unknown (active unchanged).
    bool setActive(const std::string &id);
    bool canAdd(bool activeIsPremium) const;
    // Adds an account with a fresh data dir and makes it active.
    // `activeIsPremium` is the CURRENT premium state of the active
    // account (the limit is reactive — see accountLimit()). Returns
    // nullptr at the account limit.
    const Account *add(const std::string &label, bool activeIsPremium);
    // Removes the account from the registry and returns its data dir
    // through `removedDataDir` (the caller deletes it after the client
    // is stopped). The active account cannot be removed while it is
    // active — switch away first. Returns false when unknown / active.
    bool remove(const std::string &id, std::string *removedDataDir);
    void updateLabel(const std::string &id, const std::string &label);
    // First-run migration: no registry yet but a legacy single-account
    // data dir exists (defaultDataDir()). Register it as the first
    // account IN PLACE, so the existing session keeps working.
    // No-op when the registry is non-empty.
    void adoptLegacyDir(const std::string &legacyDataDir);

    std::string configPath() const;
    std::string baseDir() const { return baseDir_; }

private:
    std::string nextId() const;

    std::string configDir_;
    std::string baseDir_;
    std::vector<Account> accounts_;
    std::string activeId_;
};

}  // namespace telim::accounts
