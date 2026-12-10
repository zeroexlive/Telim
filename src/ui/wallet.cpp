// Telim — wallet/ UI implementation. Fresh code; behaviour reference
// only (see wallet.h). No tdesktop code is copied.
//
// Honesty rules enforced here:
//   * No balance, transaction, signature or provider is ever faked.
//     Mock data comes only from wallet::mockWalletState() (labelled
//     mock) or from the clearly-labelled demo lists in this file.
//   * Every signing attempt goes through wallet::ISigner. In live
//     mode the signer is Worker B's WalletSigner, loaded from the
//     recovery phrase the user imported into this session
//     (state.phraseWords, session memory only, never persisted);
//     with no phrase loaded — or with the demo phrase — the load
//     refuses and the send is recorded as not sent, never as sent.
//   * A send whose outcome is unknown is Pending, never sent/failed.
//   * Demo phrase words are hardcoded test words, labelled DEMO, and
//     are shown only in mock mode. No real seed is ever generated or
//     stored.
//
// The send pipeline (merged wallet-signing tranche): the unsigned
// transfer BOC is built by Worker A's builder
// (src/wallet/boc_build.h) with a freshly fetched wallet sequence
// number (toncenter getWalletInformation — the contract accepts
// exactly the current seqno), signed by Worker B's WalletSigner
// (src/wallet/wallet_signer.h), and submitted through the TonWallet
// manager (sendTonWalletTransfer for user sends, with a chat record;
// sendTonWalletTransaction for application-signed moves, with no
// chat message). Gasless transfers are NOT built: no verified
// source states the gasless message layout, so the gasless BOC is
// never invented — a gasless-eligible send goes as a regular paid
// transfer and the confirm screen says so explicitly.

#include "ui/wallet.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <optional>
#include <stdexcept>

#include "json.h"
#include "ui/qr.h"
#include "wallet/mnemonic.h"

#if __has_include("wallet/boc_build.h") && \
    __has_include("wallet/signer.h") && \
    __has_include("wallet/wallet_signer.h")
#include "wallet/boc_build.h"
#include "wallet/signer.h"
#include "wallet/wallet_signer.h"
#define TELIM_WALLET_REAL_SEND 1
#endif

namespace telim::walletui {

namespace {

// ------------------------------------------------------------------ widgets
void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

void noteStr(cui_ctx *ui, const std::string &text) {
    cui_muted(ui, text.c_str());
}

bool actionRow(cui_ctx *ui, const char *label, bool primary,
               bool disabled = false) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    o.disabled = disabled;
    return cui_button_ex(ui, label, &o);
}

bool smallButton(cui_ctx *ui, const char *label, bool disabled = false) {
    cui_button_opts o{};
    o.disabled = disabled;
    return cui_button_ex(ui, label, &o);
}

void showToast(cui_ctx *ui, WalletUiState &state) {
    if (!state.toast.empty()) {
        cui_toast_ex(ui, state.toast.c_str(), nullptr);
        state.toast.clear();
    }
}

void labelRow(cui_ctx *ui, const char *key, const std::string &value) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 8;
    cui_row_begin(ui, &row);
    cui_text_ex(ui, key, nullptr);
    cui_spacer(ui);
    cui_label(ui, value.c_str());
    cui_box_end(ui);
}

bool beginDialog(cui_ctx *ui, const char *title, float width, bool &open) {
    cui_dialog_opts dopts{};
    dopts.width = width;
    return cui_dialog_begin(ui, title, &open, &dopts);
}

// Close the current screen: sub-screens return to the panel, the panel
// itself closes the wallet.
void closeScreen(WalletUiState &state) {
    if (state.screen == WalletScreen::Panel) {
        closeWallet(state);
    } else {
        state.screen = WalletScreen::Panel;
    }
}

std::string foldAscii(const std::string &s) {
    std::string out = s;
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return out;
}

// Decimal TON -> "1.5" (no unit suffix) for prefilling amount fields.
std::string tonDecimal(int64_t nano) {
    bool neg = nano < 0;
    int64_t mag = neg ? -nano : nano;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%lld.%09lld", (long long)(mag / 1000000000LL),
                  (long long)(mag % 1000000000LL));
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return neg ? "-" + s : s;
}

std::string feeLabel(const WalletUiState &state) {
    if (state.feeNano < 0)
        return "Fee quote unavailable — no live fee estimate";
    return wallet::formatTon(state.feeNano) + " (estimated, mock)";
}

std::string balanceLine(const WalletUiState &state) {
    std::string out = wallet::formatTon(state.data.balanceNano);
    if (state.data.fiatRate > 0)
        out += "  (≈ " + wallet::formatFiat(state.data.balanceNano,
                                            state.data.fiatRate,
                                            state.currency) +
               ")";
    else
        out += "  (fiat rate unavailable)";
    return out;
}

// Demo-only recovery words for the mock phrase screens. These are
// fixed test words, labelled DEMO wherever shown; they are not a real
// seed and must never be treated as one.
const char *kDemoWords[24] = {
    "abandon", "ability", "able", "about", "above", "absent",
    "absorb", "abstract", "absurd", "abuse", "access", "accident",
    "account", "accuse", "achieve", "acid", "acoustic", "acquire",
    "across", "act", "action", "actor", "actress", "actual",
};

// Mock TON-name directory (mock mode only): name -> address.
bool mockTonNameLookup(const std::string &name, std::string &address) {
    if (name == "alice.ton") {
        address = "EQAvKxAMPLEAlice00000000000000000000000000000000";
        return true;
    }
    if (name == "bob.ton") {
        address = "EQBvKxAMPLEBob000000000000000000000000000000000";
        return true;
    }
    return false;
}

// Hex dump of the sign-data text for the binary view (L14). The bytes
// shown are the request text itself — no binary payload is faked.
std::string hexDump(const std::string &text) {
    std::string out;
    char buf[8];
    for (size_t i = 0; i < text.size(); i++) {
        std::snprintf(buf, sizeof buf, "%02x ", (unsigned char)text[i]);
        out += buf;
        if ((i + 1) % 16 == 0) out += "\n";
    }
    return out;
}

bool s_openRequested = false;

void ensureSeeded(WalletUiState &state, bool mock) {
    if (!state.hasData && mock) seedMockWallet(state);
}

}  // namespace

// ---------------------------------------------------------------- pure helpers
bool parseTonAmount(const std::string &text, int64_t &nano,
                    std::string &error) {
    if (text.empty()) {
        error = "Enter an amount.";
        return false;
    }
    if (text.find(',') != std::string::npos) {
        error = "Use a dot as the decimal separator, not a comma.";
        return false;
    }
    size_t i = 0;
    bool neg = false;
    if (i < text.size() && (text[i] == '-' || text[i] == '+')) {
        neg = text[i] == '-';
        i++;
    }
    if (i >= text.size()) {
        error = "Enter an amount.";
        return false;
    }
    int64_t whole = 0;
    bool anyDigits = false;
    while (i < text.size() && std::isdigit((unsigned char)text[i])) {
        anyDigits = true;
        if (whole > (INT64_MAX - 9) / 10) {
            error = "Amount is too large.";
            return false;
        }
        whole = whole * 10 + (text[i] - '0');
        i++;
    }
    int64_t frac = 0;
    int fracDigits = 0;
    if (i < text.size() && text[i] == '.') {
        i++;
        while (i < text.size() && std::isdigit((unsigned char)text[i])) {
            if (fracDigits < 9) {
                frac = frac * 10 + (text[i] - '0');
                fracDigits++;
            } else if (text[i] != '0') {
                error = "TON has at most 9 decimal places.";
                return false;
            }
            i++;
        }
    }
    if (i != text.size() || !anyDigits) {
        error = "Enter a number, e.g. 1.5.";
        return false;
    }
    while (fracDigits < 9) {
        frac *= 10;
        fracDigits++;
    }
    if (whole > (INT64_MAX - frac) / 1000000000LL) {
        error = "Amount is too large.";
        return false;
    }
    nano = whole * 1000000000LL + frac;
    if (neg) nano = -nano;
    if (nano <= 0) {
        error = "Enter an amount greater than zero.";
        return false;
    }
    error.clear();
    return true;
}

bool parseFiatAmount(const std::string &text, double fiatRate,
                     int64_t &nano, std::string &error) {
    if (fiatRate <= 0) {
        error = "Fiat rate unavailable.";
        return false;
    }
    if (text.find(',') != std::string::npos) {
        error = "Use a dot as the decimal separator, not a comma.";
        return false;
    }
    double fiat = 0;
    try {
        size_t used = 0;
        fiat = std::stod(text, &used);
        if (used != text.size()) throw std::invalid_argument("trailing");
    } catch (...) {
        error = "Enter a number, e.g. 10.00.";
        return false;
    }
    if (!(fiat > 0) || !std::isfinite(fiat)) {
        error = "Enter an amount greater than zero.";
        return false;
    }
    long double n = (long double)fiat / (long double)fiatRate * 1e9L;
    if (n > (long double)INT64_MAX) {
        error = "Amount is too large.";
        return false;
    }
    nano = (int64_t)n;
    if (nano <= 0) {
        error = "Enter an amount greater than zero.";
        return false;
    }
    error.clear();
    return true;
}

std::string groupAddress4(const std::string &address) {
    std::string out;
    for (size_t i = 0; i < address.size(); i++) {
        if (i > 0 && i % 4 == 0) out += ' ';
        out += address[i];
    }
    return out;
}

std::string shortAddress(const std::string &address) {
    if (address.size() <= 12) return address;
    return address.substr(0, 6) + "..." + address.substr(address.size() - 4);
}

std::string sendAmountError(int64_t amountNano, int64_t balanceNano,
                            int64_t feeNano) {
    if (amountNano <= 0) return "Enter an amount.";
    if (amountNano < kWalletMinTransferNano)
        return "Amount is below the minimum of 0.1 TON.";
    int64_t need = amountNano + (feeNano > 0 ? feeNano : 0);
    if (need > balanceNano)
        return "Insufficient balance for this amount plus the fee.";
    return "";
}

int64_t estimateFeeNano(int64_t amountNano) {
    // Mock-only estimate: 0.005 TON + 0.1% of the amount.
    int64_t fee = 5000000 + amountNano / 1000;
    return fee < 5000000 ? 5000000 : fee;
}

int64_t stakingYearlyNano(int64_t stakedNano, double aprPercent) {
    return (int64_t)((long double)stakedNano * (long double)aprPercent /
                     100.0L);
}

std::string validatePasscode(const std::string &pass,
                             const std::string &confirm) {
    if (pass.size() < 4) return "Passcode must be at least 4 characters.";
    if (pass.size() > 64) return "Passcode must be at most 64 characters.";
    if (pass != confirm) return "Passcodes do not match.";
    return "";
}

std::vector<std::string> splitPhraseWords(const std::string &text) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : text) {
        if (std::isspace((unsigned char)c)) {
            if (!cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::string validateImportWords(const std::vector<std::string> &words) {
    if (words.size() != 24)
        return "Enter all 24 words (got " + std::to_string(words.size()) +
               ").";
    for (size_t i = 0; i < words.size(); i++) {
        const std::string &w = words[i];
        if (w.size() < 3 || w.size() > 12)
            return "Word " + std::to_string(i + 1) + " has an odd length.";
        for (char c : w)
            if (!std::isalpha((unsigned char)c))
                return "Word " + std::to_string(i + 1) +
                       " contains a non-letter.";
        // Wordlist check (Worker B: the TON mnemonic wordlist is the
        // BIP-39 English list, checked into the tree).
        if (!wallet::isWordlistWord(w))
            return "Word " + std::to_string(i + 1) +
                   " is not in the recovery wordlist.";
    }
    return "";
}

bool applyImportWords(WalletUiState &state,
                      const std::vector<std::string> &words,
                      std::string &errorOut) {
    errorOut = validateImportWords(words);
    if (!errorOut.empty()) return false;
    if (wallet::isDemoPhrase(words)) {
        // The first 24 BIP-39 words are public test words, never a
        // real seed (Worker B refuses them at load time too).
        errorOut = "Those are the public demo words, not a real "
                   "recovery phrase — they can never hold funds.";
        return false;
    }
    for (size_t i = 0; i < words.size(); i++)
        std::snprintf(state.phraseWords[i], sizeof state.phraseWords[i],
                      "%s", words[i].c_str());
    // Session memory only: phraseWords is never written to disk.
    state.importBuf[0] = '\0';
    return true;
}

bool commentTooLong(const std::string &comment) {
    return comment.size() > kWalletCommentMaxChars;
}

const std::vector<FiatCurrency> &fiatCurrencies() {
    static const std::vector<FiatCurrency> kList = {
        {"USD", "US Dollar"}, {"EUR", "Euro"}, {"GBP", "British Pound"},
        {"JPY", "Japanese Yen"}, {"RUB", "Russian Ruble"},
        {"UAH", "Ukrainian Hryvnia"}, {"TRY", "Turkish Lira"},
        {"AED", "UAE Dirham"}, {"AUD", "Australian Dollar"},
        {"CAD", "Canadian Dollar"}, {"CHF", "Swiss Franc"},
        {"CNY", "Chinese Yuan"}, {"INR", "Indian Rupee"},
        {"KRW", "South Korean Won"}, {"BRL", "Brazilian Real"},
        {"MXN", "Mexican Peso"}, {"PLN", "Polish Zloty"},
        {"SEK", "Swedish Krona"}, {"NOK", "Norwegian Krone"},
        {"DKK", "Danish Krone"}, {"CZK", "Czech Koruna"},
        {"HUF", "Hungarian Forint"}, {"ILS", "Israeli Shekel"},
        {"THB", "Thai Baht"}, {"SGD", "Singapore Dollar"},
        {"HKD", "Hong Kong Dollar"}, {"NZD", "New Zealand Dollar"},
        {"ZAR", "South African Rand"},
    };
    return kList;
}

std::vector<FiatCurrency> filterCurrencies(const std::string &query) {
    std::vector<FiatCurrency> out;
    std::string q = foldAscii(query);
    for (const auto &c : fiatCurrencies()) {
        if (q.empty() ||
            foldAscii(c.code).find(q) != std::string::npos ||
            foldAscii(c.name).find(q) != std::string::npos)
            out.push_back(c);
    }
    return out;
}

SignOutcome mapSignResult(wallet::SignResult r, std::string &message) {
    switch (r) {
        case wallet::SignResult::Ok:
            message = "Signed.";
            return SignOutcome::Unknown;  // caller treats Ok as pending
        case wallet::SignResult::RefusedNoEngine:
            message = "Signing engine not available — nothing was sent. "
                      "The wallet signing engine is an external library "
                      "that is not connected in this build.";
            return SignOutcome::RefusedNoEngine;
        case wallet::SignResult::Locked:
            message = "Vault is locked — unlock it and try again. "
                      "Nothing was sent.";
            return SignOutcome::Locked;
        case wallet::SignResult::Invalid:
            message = "Invalid send data — nothing was sent.";
            return SignOutcome::Invalid;
    }
    message = "Unknown signing result — shown as pending, never sent.";
    return SignOutcome::Unknown;
}

const char *tonConnectPhaseName(TonConnectPhase phase) {
    switch (phase) {
        case TonConnectPhase::Loading: return "Loading";
        case TonConnectPhase::Locked: return "Locked";
        case TonConnectPhase::Restore: return "Restore";
        case TonConnectPhase::Confirm: return "Confirm";
        case TonConnectPhase::Notice: return "Notice";
        case TonConnectPhase::Unhandled: return "Unhandled";
    }
    return "";
}

// ---------------------------------------------------------------- entry points
void seedMockWallet(WalletUiState &state) {
    state.data = wallet::mockWalletState();
    state.hasData = true;
    state.currency = "USD";
    state.recentRecipients = {
        {"Alice", "EQAvKxAMPLEAlice00000000000000000000000000000000",
         "alice.ton"},
        {"Bob", "EQBvKxAMPLEBob000000000000000000000000000000000",
         "bob.ton"},
        {"Carol", "EQCvKxAMPLECarol0000000000000000000000000000000", ""},
    };
    state.connectedApps = {
        {"Fragment", "fragment.com", "Nov 2026"},
        {"Getgems", "getgems.io", "Dec 2026"},
    };
    state.parkedWallets = {
        "EQDparkedWALLET100000000000000000000000000000000",
        "EQDparkedWALLET200000000000000000000000000000000",
    };
    state.stakedNano = 12500000000LL;  // 12.5 TON (mock)
    state.backupEnabled = false;
    state.vaultKind = VaultKind::Passcode;
    state.vaultUnlocked = false;
    state.vaultLocked = false;
    state.hardwareAvailable = false;
    for (int i = 0; i < 24; i++)
        std::snprintf(state.phraseWords[i], sizeof state.phraseWords[i],
                      "%s", kDemoWords[i]);
}

void openWalletPanel(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::Panel;
}

void openWalletReceive(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::Receive;
}

void openWalletSend(WalletUiState &state, bool mock,
                    const std::string &recipientAddress, int64_t amountNano) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.recipientAddress = recipientAddress;
    state.recipientName.clear();
    state.recipientTonName.clear();
    state.tonNameState = TonNameState::Idle;
    state.sendOutcome = SendOutcome::None;
    state.sendMessage.clear();
    state.amountError.clear();
    state.feeChanged = false;
    if (amountNano > 0) {
        state.amountNano = amountNano;
        std::snprintf(state.amountTonBuf, sizeof state.amountTonBuf, "%s",
                      tonDecimal(amountNano).c_str());
    }
    state.feeNano = mock ? estimateFeeNano(state.amountNano) : -1;
    state.screen = recipientAddress.empty() ? WalletScreen::SendRecipient
                                            : WalletScreen::Send;
    // Fetch the sequence number now so it is usually ready by the
    // time the user reaches the confirm screen. In mock mode there
    // is no live transport, so no fetch is attempted.
    if (!mock && !state.walletSeqnoKnown && !state.walletSeqnoFetching)
        (void)requestWalletSeqno(state);
}

void openWalletSendToUser(WalletUiState &state, bool mock,
                          const std::string &userName,
                          const std::string &address) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.recipientName = userName;
    state.recipientAddress = address;
    state.recipientTonName.clear();
    state.tonNameState = TonNameState::Idle;
    state.sendOutcome = SendOutcome::None;
    state.sendMessage.clear();
    state.feeNano = mock ? estimateFeeNano(state.amountNano) : -1;
    state.screen = WalletScreen::Send;
    if (!mock && !state.walletSeqnoKnown && !state.walletSeqnoFetching)
        (void)requestWalletSeqno(state);
}

void openWalletTxDetails(WalletUiState &state, bool mock, int txIndex) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.selectedTx = txIndex;
    state.txOpenedFromOutside = false;
    state.screen = WalletScreen::TxDetails;
}

void openWalletCollectible(WalletUiState &state, bool mock, int index) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.selectedCollectible = index;
    state.showInGifts = false;
    state.giftMoveState = GiftMoveState::None;
    state.screen = WalletScreen::CollectiblePreview;
}

void openWalletStaking(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::StakingIntro;
}

void openWalletKeys(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::BackupHub;
}

void openWalletCurrency(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::Currency;
}

void openWalletTonConnect(WalletUiState &state, bool mock,
                          const std::string &appName,
                          const std::string &domain) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.connectAppName = appName;
    state.connectDomain = domain;
    state.connectPermissions = {"View your wallet address",
                                "View your TON balance",
                                "Request transactions (with approval)"};
    state.requestMessage.clear();
    state.screen = WalletScreen::TonConnect;
}

void openWalletTonConnectApps(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.disconnectIndex = -1;
    state.screen = WalletScreen::TonConnectApps;
}

void openWalletTonConnectRequest(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.requestPhase = TonConnectPhase::Confirm;
    state.requestAmountNano = 1000000000LL;  // 1 TON (mock request)
    state.requestFeeNano = mock ? estimateFeeNano(1000000000LL) : -1;
    state.requestEmulationOk = mock;
    state.requestBlindSigning = false;
    state.requestSignBinary = false;
    state.requestSignData = "Transfer 1 TON to EQDappRecipient000000000000000000000000000";
    state.requestMessage.clear();
    state.screen = WalletScreen::TonConnectRequest;
}

void openWalletUnlock(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::Unlock;
}

void openWalletHowItWorks(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::HowItWorks;
}

void openWalletFirstGrams(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::FirstGrams;
}

void openWalletImport(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.screen = WalletScreen::Import;
}

void openWalletConflict(WalletUiState &state, bool mock) {
    ensureSeeded(state, mock);
    state.panelOpen = true;
    state.selectedParked = -1;
    state.screen = WalletScreen::Conflict;
}

void closeWallet(WalletUiState &state) {
    state.panelOpen = false;
    state.screen = WalletScreen::None;
    state.sendOutcome = SendOutcome::None;
    state.sendMessage.clear();
}

void requestOpenWalletPanel() { s_openRequested = true; }

void openWalletDebug(WalletUiState &state, const char *value) {
    std::string v = value ? value : "";
    seedMockWallet(state);
    state.panelOpen = true;
    if (v == "receive") {
        state.screen = WalletScreen::Receive;
    } else if (v == "send") {
        state.screen = WalletScreen::SendRecipient;
    } else if (v == "send-confirm") {
        state.recipientName = "Alice";
        state.recipientAddress =
            "EQAvKxAMPLEAlice00000000000000000000000000000000";
        state.amountNano = 1500000000LL;
        std::snprintf(state.amountTonBuf, sizeof state.amountTonBuf, "1.5");
        state.feeNano = estimateFeeNano(state.amountNano);
        state.confirmedFeeNano = state.feeNano;
        state.screen = WalletScreen::Send;
    } else if (v == "send-submitted" || v == "send-pending") {
        // New tx-state display: a journalled send on the panel.
        state.recipientName = "Alice";
        state.recipientAddress =
            "EQAvKxAMPLEAlice00000000000000000000000000000000";
        state.amountNano = 1500000000LL;
        PendingSend journal;
        journal.operationId = "op-1";
        journal.recipientAddress = state.recipientAddress;
        journal.amountNano = state.amountNano;
        journal.msgHashBase64 = "MOCKMSGHASH0000000000000000000000000000";
        if (v == "send-submitted") {
            journal.txId = "MOCKTXID00000000000000000000000000000001";
            journal.resolved = true;
            state.sendOutcome = SendOutcome::Submitted;
            state.sendTxId = journal.txId;
            state.sendMsgHash = journal.msgHashBase64;
            state.sendMessage = "Transfer confirmed — tx " +
                                state.sendTxId + ".";
        } else {
            state.sendOutcome = SendOutcome::Pending;
            state.sendMsgHash = journal.msgHashBase64;
            state.sendMessage =
                "Transfer submitted — outcome unknown, shown as pending.";
        }
        state.pendingSends.push_back(journal);
        state.screen = WalletScreen::Panel;
    } else if (v == "tx") {
        state.selectedTx = 0;
        state.screen = WalletScreen::TxDetails;
    } else if (v == "collectibles") {
        state.panelTab = 1;
        state.screen = WalletScreen::Panel;
    } else if (v == "collectible") {
        state.selectedCollectible = 0;
        state.screen = WalletScreen::CollectiblePreview;
    } else if (v == "staking") {
        state.screen = WalletScreen::StakingIntro;
    } else if (v == "phrase") {
        state.screen = WalletScreen::PhraseWarning;
    } else if (v == "backup") {
        state.screen = WalletScreen::BackupHub;
    } else if (v == "import") {
        state.screen = WalletScreen::Import;
    } else if (v == "replace") {
        state.screen = WalletScreen::Replace;
    } else if (v == "conflict") {
        state.screen = WalletScreen::Conflict;
    } else if (v == "unlock") {
        state.screen = WalletScreen::Unlock;
    } else if (v == "passcode") {
        state.screen = WalletScreen::PasscodeCreate;
    } else if (v == "protection") {
        state.screen = WalletScreen::KeyProtection;
    } else if (v == "currency") {
        state.screen = WalletScreen::Currency;
    } else if (v == "connect") {
        openWalletTonConnect(state, true, "Fragment", "fragment.com");
    } else if (v == "apps") {
        state.screen = WalletScreen::TonConnectApps;
    } else if (v == "request") {
        openWalletTonConnectRequest(state, true);
    } else if (v == "how") {
        state.screen = WalletScreen::HowItWorks;
    } else if (v == "firstgrams") {
        state.screen = WalletScreen::FirstGrams;
    } else if (v == "busy") {
        state.screen = WalletScreen::Busy;
    } else {
        // "1", "panel", and anything unknown open the panel.
        state.screen = WalletScreen::Panel;
    }
}

namespace {

// Mirrors a journalled send into the history list as a sending row
// (wallet.md L5: the history gains a sending row while a send
// settles). The row is updated in place by applyTonWalletResponse
// when the transfer result arrives.
void syncJournalRowToHistory(WalletUiState &state,
                             const PendingSend &send) {
    for (auto &tx : state.data.history) {
        if (tx.id == send.operationId) {
            tx.status = send.resolved ? "Sent" : "Pending";
            if (send.resolved && !send.txId.empty()) tx.id = send.txId;
            return;
        }
    }
    wallet::TxItem row;
    row.id = send.operationId;
    row.incoming = false;
    row.amountNano = send.amountNano;
    row.address = send.recipientAddress;
    row.status = "Pending";
    state.data.history.insert(state.data.history.begin(), row);
}

}  // namespace

// ---------------------------------------------------------------- seqno
// The wallet sequence number comes from toncenter
// getWalletInformation (docs.ton.org: "Call this before sending any
// transaction to get the current seqno"). TDLib exposes no seqno, so
// this is the only source. GET getWalletInformation?address=<addr>
// answers {"ok":true,"result":{"wallet":true,
// "wallet_type":"wallet v4 r2","seqno":N,"wallet_id":M,...}}; an
// uninitialized wallet reports seqno 0.

namespace {

// Percent-encodes one query value (unreserved characters kept).
std::string tonCenterUrlEncode(const std::string &value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : value) {
        bool unreserved =
            (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~';
        if (unreserved) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[(c >> 4) & 0xF];
            out += kHex[c & 0xF];
        }
    }
    return out;
}

}  // namespace

std::string buildWalletInfoQuery(const std::string &address) {
    return "address=" + tonCenterUrlEncode(address);
}

bool parseWalletSeqnoResponse(const std::string &text, int32_t &seqnoOut,
                              int32_t &walletIdOut, std::string &errorOut) {
    seqnoOut = -1;
    walletIdOut = 698983191;  // v4R2 default when the response has none
    Json body;
    if (!jsonParse(text, body)) {
        errorOut = "The wallet service answered with unreadable data.";
        return false;
    }
    const Json *ok = body.find("ok");
    if (!ok || !ok->asBool(false)) {
        const Json *err = body.find("error");
        errorOut = err ? "The wallet service refused the request: " +
                             err->asString()
                       : "The wallet service refused the request.";
        return false;
    }
    const Json *result = body.find("result");
    if (!result) {
        errorOut = "The wallet service answered without a result.";
        return false;
    }
    const Json *wallet = result->find("wallet");
    if (!wallet || !wallet->asBool(false)) {
        errorOut = "This address is not a recognized TON wallet "
                   "contract.";
        return false;
    }
    // The send builder only speaks v4R2. A wallet of another version
    // (v5, tg-wallet, ...) would reject a v4R2 message, so refuse
    // rather than build a message the contract cannot execute. An
    // absent type is assumed v4R2 (the Telegram default).
    const Json *type = result->find("wallet_type");
    if (type && type->asString().find("v4") == std::string::npos) {
        errorOut = "This wallet is a " + type->asString() +
                   " contract — sends are built for v4 wallets only.";
        return false;
    }
    const Json *seqno = result->find("seqno");
    if (!seqno) {
        errorOut = "The wallet service answered without a sequence "
                   "number.";
        return false;
    }
    int64_t n = seqno->asInt(-1);
    if (n < 0 || n > INT32_MAX) {
        errorOut = "The wallet service answered with an invalid "
                   "sequence number.";
        return false;
    }
    seqnoOut = static_cast<int32_t>(n);
    const Json *walletId = result->find("wallet_id");
    if (walletId) {
        int64_t w = walletId->asInt(698983191);
        if (w > 0 && w <= INT32_MAX)
            walletIdOut = static_cast<int32_t>(w);
    }
    return true;
}

bool requestWalletSeqno(WalletUiState &state) {
    state.seqnoError.clear();
    if (state.data.address.empty()) {
        state.seqnoError = "No wallet address is known yet.";
        return false;
    }
    if (!state.requestTonCenter) {
        state.seqnoError =
            "No live transport is wired — the sequence number cannot "
            "be fetched.";
        return false;
    }
    int64_t extra = state.requestTonCenter(
        "getWalletInformation", false,
        buildWalletInfoQuery(state.data.address));
    if (extra == 0) {
        state.seqnoError = "The sequence-number request could not be "
                           "started.";
        return false;
    }
    state.seqnoExtra = extra;
    state.walletSeqnoFetching = true;
    return true;
}

// Builds the unsigned transfer BOC for a transfer (Worker A).
// Returns false + message when the transfer cannot be built. The
// builder needs a freshly fetched sequence number: the v4R2 contract
// accepts exactly the current seqno, and a stale one is rejected
// on-chain, so an unknown seqno refuses the build rather than
// guessing (0 is only correct for a wallet that has never sent).
// valid_until is now + 60 s (the ton-crypto wallet default); the
// caller must pass a future timestamp, and the builder trusts it.
//
// Gasless: no gasless BOC is built — no verified source states the
// gasless message layout, so it is never invented. A
// gasless-eligible send goes as a regular paid transfer and the
// confirm screen says so explicitly (never a silent fallback).
bool buildTransferBocs(WalletUiState &state,
                       const std::string &recipientAddress,
                       int64_t amountNano, const std::string &comment,
                       std::string &regularBoc, std::string &gaslessBoc,
                       std::string &error) {
#if defined(TELIM_WALLET_REAL_SEND)
    (void)gaslessBoc;  // regular-only: no gasless builder exists (above)
    if (!state.walletSeqnoKnown) {
        if (state.walletSeqnoFetching) {
            error = "Still fetching the wallet sequence number — "
                    "please wait a moment.";
        } else if (!state.seqnoError.empty()) {
            error = "Could not fetch the wallet sequence number: " +
                    state.seqnoError;
        } else {
            error = "The wallet sequence number is not known yet — "
                    "open the send screen again to fetch it.";
        }
        return false;
    }
    wallet::TransferParams params;
    params.destination = recipientAddress;
    params.amount_nano = amountNano;
    params.comment = comment;
    params.seqno = state.walletSeqno;
    params.valid_until =
        static_cast<int32_t>(std::time(nullptr) + 60);
    params.wallet_id = state.chainWalletId;
    params.bounce = true;
    regularBoc = wallet::buildUnsignedTransferBoc(params);
    if (regularBoc.empty()) {
        error = "Could not build the transfer (check the address, "
                "amount and comment).";
        return false;
    }
    gaslessBoc.clear();
    return true;
#else
    (void)state;
    (void)recipientAddress;
    (void)amountNano;
    (void)comment;
    (void)regularBoc;
    (void)gaslessBoc;
    error = "The transfer builder is not available in this build — "
            "nothing was sent.";
    return false;
#endif
}

// Builds the unsigned BOC for a "Move to My Gifts" collectible move
// (Worker A's TEP-62 NFT-transfer builder, opcode 0x5FCC3D14): the
// internal message goes to the NFT item contract, and the new owner
// is the user's own wallet — the move takes an address-held gift
// into the user's Telegram gifts. forward_amount is 0 (no value is
// forwarded with the NFT); the attached 0.05 TON covers the item
// contract's gas, and any excess returns to response_address (the
// user's wallet). Same seqno gate as transfers.
bool buildMoveBoc(WalletUiState &state, const std::string &nftAddress,
                  std::string &regularBoc, std::string &error) {
#if defined(TELIM_WALLET_REAL_SEND)
    if (!state.walletSeqnoKnown) {
        if (state.walletSeqnoFetching) {
            error = "Still fetching the wallet sequence number — "
                    "please wait a moment.";
        } else if (!state.seqnoError.empty()) {
            error = "Could not fetch the wallet sequence number: " +
                    state.seqnoError;
        } else {
            error = "The wallet sequence number is not known yet — "
                    "open the collectible again to fetch it.";
        }
        return false;
    }
    wallet::NftTransferParams params;
    params.nft_address = nftAddress;
    params.amount_nano = kCollectibleTransferAttachedNano;
    params.body.new_owner = state.data.address;
    params.body.response_address = state.data.address;
    params.body.forward_amount_nano = 0;
    params.body.forward_comment.clear();
    params.body.query_id = 0;
    params.seqno = state.walletSeqno;
    params.valid_until =
        static_cast<int32_t>(std::time(nullptr) + 60);
    params.wallet_id = state.chainWalletId;
    params.bounce = true;
    regularBoc = wallet::buildNftTransferBoc(params);
    if (regularBoc.empty()) {
        error = "Could not build the gift move (check the wallet "
                "address and balance).";
        return false;
    }
    return true;
#else
    (void)state;
    (void)nftAddress;
    (void)regularBoc;
    error = "The transfer builder is not available in this build — "
            "nothing was moved.";
    return false;
#endif
}

// Loads the real signer from the recovery phrase the user imported
// into this session (state.phraseWords). Keys exist only for the
// sign call: the SignerKeys destructor wipes them right after.
// Returns nullopt + message when no usable phrase is loaded — the
// demo phrase and an absent phrase both refuse here, so a send can
// never sign with test words.
#if defined(TELIM_WALLET_REAL_SEND)
std::optional<wallet::WalletSigner> loadStateSigner(
    WalletUiState &state, std::string &errorOut) {
    std::vector<std::string> words;
    for (const auto &w : state.phraseWords) {
        if (w[0] != '\0') words.emplace_back(w);
    }
    if (words.size() != 24) {
        errorOut = "No recovery phrase is loaded for this session — "
                   "import your wallet first.";
        return std::nullopt;
    }
    wallet::SignerKeys keys;
    wallet::KeyLoadResult r =
        wallet::loadSignerKeys(words, "", keys);
    if (r != wallet::KeyLoadResult::Ok) {
        if (r == wallet::KeyLoadResult::DemoPhraseRefused) {
            errorOut = "The stored phrase is the public demo phrase — "
                       "it can never sign.";
        } else {
            errorOut = "The stored phrase could not be loaded — check "
                       "the words, or the phrase needs a password "
                       "(not supported yet).";
        }
        return std::nullopt;
    }
    return wallet::WalletSigner(std::move(keys));
}
#endif

SendOutcome submitSend(WalletUiState &state, wallet::ISigner &signer) {
    // Confirm gate: the confirm box is the only caller, and the fee
    // must still be the confirmed one — a changed fee needs a fresh
    // confirmation (wallet.md L5, FeeChangeNeedsConfirmation). The
    // gate is re-checked here so no submit path can bypass it.
    if (state.feeChanged || state.feeNano != state.confirmedFeeNano) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage =
            "The fee changed since the quote — please confirm again.";
        state.toast = state.sendMessage;
        return state.sendOutcome;
    }
    if (state.amountNano < wallet::kMinTransferNano) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage = "Amount is below the 0.1 TON minimum.";
        state.toast = state.sendMessage;
        return state.sendOutcome;
    }
    if (commentTooLong(state.commentBuf)) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage = "Comment is too long.";
        state.toast = state.sendMessage;
        return state.sendOutcome;
    }
    if (!state.vaultUnlocked &&
        state.vaultKind == VaultKind::Passcode) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage = "The vault is locked — unlock it to send.";
        state.toast = state.sendMessage;
        return state.sendOutcome;
    }
    std::string regularBoc, gaslessBoc, error;
    if (!buildTransferBocs(state, state.recipientAddress,
                           state.amountNano, state.commentBuf, regularBoc,
                           gaslessBoc, error)) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage = error;
        state.toast = state.sendMessage;
        return state.sendOutcome;
    }
    return submitSignedTransfer(state, signer, regularBoc, gaslessBoc);
}

SendOutcome submitSignedTransfer(WalletUiState &state,
                                 wallet::ISigner &signer,
                                 const std::string &regularBocBase64,
                                 const std::string &gaslessBocBase64) {
    std::string signedRegular;
    wallet::SignResult r = signer.sign(regularBocBase64, signedRegular);
    std::string message;
    (void)mapSignResult(r, message);
    if (r != wallet::SignResult::Ok) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage = message;
        state.toast = state.sendMessage;
        return state.sendOutcome;
    }
    std::string signedGasless;
    if (!gaslessBocBase64.empty()) {
        r = signer.sign(gaslessBocBase64, signedGasless);
        (void)mapSignResult(r, message);
        if (r != wallet::SignResult::Ok) {
            // Half-signed is never submitted: refuse the whole send.
            state.sendOutcome = SendOutcome::NotSent;
            state.sendMessage = message;
            state.toast = state.sendMessage;
            return state.sendOutcome;
        }
    }
    if (!state.submitTransfer) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage = "No live transport is wired — the signed "
                            "transfer was not submitted.";
        state.toast = state.sendMessage;
        return state.sendOutcome;
    }
    int32_t sendingId = ++state.lastSendingId;
    SignedTransfer transfer;
    transfer.userId = state.recipientUserId;
    transfer.address = state.recipientAddress;
    transfer.amountNano = state.amountNano;
    transfer.comment = state.commentBuf;
    transfer.commentEncrypted = state.commentEncrypted;
    transfer.sendingId = sendingId;
    transfer.regularSignedBase64 = signedRegular;
    transfer.gaslessSignedBase64 = signedGasless;
    int64_t extra = state.submitTransfer(transfer);
    if (extra == 0) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage = "The transfer could not be submitted.";
        state.toast = state.sendMessage;
        return state.sendOutcome;
    }
    // The in-flight message may consume the sequence number, so the
    // cached value is single-use: the next send re-fetches it rather
    // than reusing a possibly consumed seqno.
    state.walletSeqnoKnown = false;
    state.walletSeqno = -1;
    // Journal the send (wallet.md §7 item 8): the operation id lets
    // the outcome be reconciled later, including across restarts
    // once the journal is persisted (follow-up).
    PendingSend journal;
    journal.operationId = "op-" + std::to_string(sendingId);
    journal.recipientAddress = state.recipientAddress;
    journal.amountNano = state.amountNano;
    journal.gasless = !gaslessBocBase64.empty();
    state.pendingSends.push_back(journal);
    syncJournalRowToHistory(state, journal);
    state.sendExtra = extra;
    state.sendOutcome = SendOutcome::Pending;
    state.sendMessage =
        "Signed and submitted — delivery is unconfirmed, shown as "
        "pending, never as sent.";
    state.toast = state.sendMessage;
    return state.sendOutcome;
}

void submitCollectibleMove(WalletUiState &state,
                           wallet::ISigner &signer) {
    if (state.selectedCollectible < 0 ||
        state.selectedCollectible >=
            (int)state.data.collectibles.size()) {
        state.giftMoveState = GiftMoveState::Blocked;
        return;
    }
    if (state.data.balanceNano < kCollectibleTransferAttachedNano) {
        state.giftMoveState = GiftMoveState::Shortfall;
        return;
    }
    // The move is an NFT transfer of the collectible to the user's
    // own wallet (TEP-62, opcode 0x5FCC3D14 — Worker A's
    // buildNftTransferBoc), not a plain transfer to the item
    // contract: a plain transfer would not move the NFT at all.
    std::string regularBoc, error;
    if (!buildMoveBoc(
            state,
            state.data.collectibles[state.selectedCollectible].address,
            regularBoc, error)) {
        state.giftMoveState = GiftMoveState::Refused;
        state.toast = error;
        return;
    }
    std::string signedOut;
    wallet::SignResult r = signer.sign(regularBoc, signedOut);
    std::string message;
    (void)mapSignResult(r, message);
    if (r != wallet::SignResult::Ok) {
        state.giftMoveState = GiftMoveState::Refused;
        state.toast = message;
        return;
    }
    if (!state.submitTransaction) {
        state.giftMoveState = GiftMoveState::Refused;
        state.toast = "No live transport is wired — nothing was moved.";
        return;
    }
    int64_t extra = state.submitTransaction(signedOut, "");
    if (extra == 0) {
        state.giftMoveState = GiftMoveState::Refused;
        state.toast = "The move could not be submitted.";
        return;
    }
    // Single-use sequence number (see submitSignedTransfer).
    state.walletSeqnoKnown = false;
    state.walletSeqno = -1;
    state.txExtra = extra;
    state.giftMoveState = GiftMoveState::Pending;
    state.toast = "Move submitted — outcome unknown, shown as pending.";
}

SendOutcome submitTonConnectRequest(WalletUiState &state,
                                    wallet::ISigner &signer) {
    std::string payload;
    std::string signedOut;
    wallet::SignResult r = signer.sign(payload, signedOut);
    std::string message;
    SignOutcome o = mapSignResult(r, message);
    (void)o;
    if (r == wallet::SignResult::Ok) {
        state.requestMessage =
            "Signed, but delivery is unconfirmed — shown as pending.";
        return SendOutcome::Pending;
    }
    state.requestMessage = message;
    state.toast = message;
    return SendOutcome::NotSent;
}

// ---------------------------------------------------------------- TDLib routing
// Reconciles one journalled send against a TonWalletTransferResult
// (or an error frame). `txId` empty + no error means the transaction
// is still pending — the journal entry stays unresolved and the
// outcome stays Pending.
void reconcileSendResult(WalletUiState &state, const Json &result,
                         bool isError, const std::string &errorText) {
    PendingSend *entry = nullptr;
    for (auto &p : state.pendingSends) {
        if (!p.resolved && p.msgHashBase64.empty()) {
            entry = &p;  // the in-flight send (no msg_hash yet)
            break;
        }
    }
    if (isError) {
        state.sendOutcome = SendOutcome::NotSent;
        state.sendMessage = errorText.empty()
                                ? "The transfer failed."
                                : "The transfer failed: " + errorText;
        state.toast = state.sendMessage;
        if (entry) {
            // Drop the unresolved journal entry's pending row: mark
            // it failed instead of leaving it pending forever.
            for (auto &tx : state.data.history)
                if (tx.id == entry->operationId) tx.status = "Failed";
            state.pendingSends.erase(
                std::remove_if(state.pendingSends.begin(),
                               state.pendingSends.end(),
                               [&](const PendingSend &p) {
                                   return p.operationId ==
                                          entry->operationId;
                               }),
                state.pendingSends.end());
        }
        state.sendExtra = 0;
        return;
    }
    const Json *msgHash = result.find("msg_hash");
    if (msgHash) state.sendMsgHash = msgHash->asString();
    const Json *tx = result.find("transaction");
    bool confirmed = tx && !tx->isNull();
    std::string txId;
    if (confirmed) {
        const Json *id = tx->find("id");
        if (id) txId = id->asString();
    }
    if (entry) {
        entry->msgHashBase64 = state.sendMsgHash;
        entry->txId = txId;
        entry->resolved = confirmed;
    }
    if (confirmed) {
        state.sendTxId = txId;
        state.sendOutcome = SendOutcome::Submitted;
        state.sendMessage = txId.empty()
                                ? "Transfer confirmed."
                                : "Transfer confirmed — tx " + txId + ".";
        if (entry) syncJournalRowToHistory(state, *entry);
    } else {
        state.sendOutcome = SendOutcome::Pending;
        state.sendMessage =
            "Transfer submitted — outcome unknown, shown as pending. "
            "Use the message hash to check it later.";
        if (entry) syncJournalRowToHistory(state, *entry);
    }
    state.toast = state.sendMessage;
    state.sendExtra = 0;
}

bool applyTonWalletUpdate(WalletUiState &state, const Json &frame) {
    std::string type = frame.tdType();
    if (type == "updateTonWalletState") {
        const Json *s = frame.find("state");
        if (!s) return false;
        const Json *address = s->find("address");
        const Json *amount = s->find("gram_amount");
        const Json *creating = s->find("is_being_created");
        const Json *backup = s->find("is_backup_enabled");
        if (address) state.data.address = address->asString();
        if (amount) state.data.balanceNano = amount->asInt();
        if (backup) state.backupEnabled = backup->asBool(false);
        if (creating && creating->asBool(false)) {
            state.data.presence = wallet::Presence::Provisioning;
        } else if (state.data.address.empty()) {
            state.data.presence = wallet::Presence::Missing;
        } else {
            state.data.presence = wallet::Presence::Ready;
        }
        state.hasData = true;
        return true;
    }
    if (type == "updateTonWalletGaslessTransfersInfo") {
        const Json *info = frame.find("info");
        if (!info) return false;
        const Json *left = info->find("left_count");
        const Json *relayer = info->find("relayer_address");
        const Json *reset = info->find("reset_date");
        if (left)
            state.gaslessTerms.remainingFreeTransfers = left->asInt();
        if (relayer) state.gaslessTerms.relayer = relayer->asString();
        if (reset) state.gaslessResetDate = (int32_t)reset->asInt();
        state.hasGaslessTerms = true;
        return true;
    }
    return false;
}

bool applyTonWalletResponse(WalletUiState &state, const Json &frame) {
    const Json *extra = frame.find("@extra");
    if (!extra) return false;
    int64_t extraId = extra->asInt();
    std::string type = frame.tdType();
    if (type == "tonWalletTransferResult") {
        if (state.sendExtra != 0 && extraId == state.sendExtra) {
            reconcileSendResult(state, frame, false, "");
            return true;
        }
        if (state.txExtra != 0 && extraId == state.txExtra) {
            // Collectible move result: same three-way shape.
            const Json *tx = frame.find("transaction");
            bool confirmed = tx && !tx->isNull();
            std::string txId;
            if (confirmed) {
                const Json *id = tx->find("id");
                if (id) txId = id->asString();
            }
            state.txExtra = 0;
            if (confirmed) {
                state.giftMoveState = GiftMoveState::None;
                state.toast = txId.empty()
                                  ? "Gift moved."
                                  : "Gift moved — tx " + txId + ".";
            } else {
                state.giftMoveState = GiftMoveState::Pending;
                state.toast =
                    "Move submitted — outcome unknown, shown as pending.";
            }
            return true;
        }
        return false;
    }
    if (type == "text") {
        // toncenter getWalletInformation response (seqno fetch):
        // the raw toncenter JSON body arrives as the Text payload.
        if (state.seqnoExtra != 0 && extraId == state.seqnoExtra) {
            state.seqnoExtra = 0;
            state.walletSeqnoFetching = false;
            const Json *text = frame.find("text");
            int32_t seqno = -1;
            int32_t walletId = 698983191;
            std::string parseError;
            if (text && parseWalletSeqnoResponse(text->asString(), seqno,
                                                 walletId, parseError)) {
                state.walletSeqno = seqno;
                state.chainWalletId = walletId;
                state.walletSeqnoKnown = true;
                state.seqnoError.clear();
            } else {
                state.walletSeqnoKnown = false;
                state.seqnoError =
                    parseError.empty()
                        ? "The wallet service answered with unreadable "
                          "data."
                        : parseError;
            }
            return true;
        }
        return false;
    }
    if (type == "error") {
        const Json *message = frame.find("message");
        std::string text = message ? message->asString() : "";
        if (state.seqnoExtra != 0 && extraId == state.seqnoExtra) {
            state.seqnoExtra = 0;
            state.walletSeqnoFetching = false;
            state.walletSeqnoKnown = false;
            state.seqnoError = text.empty()
                                   ? "The sequence-number request failed."
                                   : text;
            return true;
        }
        if (state.sendExtra != 0 && extraId == state.sendExtra) {
            reconcileSendResult(state, frame, true, text);
            return true;
        }
        if (state.txExtra != 0 && extraId == state.txExtra) {
            state.txExtra = 0;
            state.giftMoveState = GiftMoveState::Refused;
            state.toast = text.empty() ? "The move failed."
                                       : "The move failed: " + text;
            return true;
        }
        return false;
    }
    return false;
}

namespace {

// ---------------------------------------------------------------- panel L1/L2
void drawPanelMenu(cui_ctx *ui, WalletUiState &state, bool mock) {
    (void)mock;
    if (smallButton(ui, state.panelMenuOpen ? "Close panel menu"
                                            : "Panel menu (Currency, Keys, ...)"))
        state.panelMenuOpen = !state.panelMenuOpen;
    if (!state.panelMenuOpen) return;
    cui_separator(ui);
    std::string cur = "Currency: " + state.currency;
    if (actionRow(ui, cur.c_str(), false))
        state.screen = WalletScreen::Currency;
    // Key protection: Full custody mode only (wallet.md §3 control 16).
    bool full = state.data.mode == wallet::DeviceMode::Full;
    if (actionRow(ui, "Key protection", false, !full))
        state.screen = WalletScreen::KeyProtection;
    if (!full)
        note(ui, "Key protection needs Full custody mode.");
    // Keys: presence Ready only (control 17).
    bool ready = state.data.presence == wallet::Presence::Ready;
    if (actionRow(ui, "Keys", false, !ready))
        state.screen = WalletScreen::BackupHub;
    if (!ready) note(ui, "Keys need a ready wallet.");
    // Connected apps: Ready + at least one session (control 18).
    bool hasApps = ready && !state.connectedApps.empty();
    if (actionRow(ui, "Connected apps", false, !hasApps))
        state.screen = WalletScreen::TonConnectApps;
    if (actionRow(ui, "How it works", false))
        state.screen = WalletScreen::HowItWorks;
}

void drawWalletPanel(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Wallet", kWalletPanelWidth, open)) return;
    if (!open) {
        closeWallet(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    if (mock) note(ui, "Mock wallet — demo data, not real funds.");
    if (!state.hasData) {
        cui_spinner_ex(ui, 32, nullptr);
        note(ui, "Loading wallet…");
        cui_dialog_end(ui);
        return;
    }
    using wallet::Presence;
    using wallet::DeviceMode;
    Presence p = state.data.presence;
    if (p == Presence::Unknown || p == Presence::Provisioning) {
        cui_spinner_ex(ui, 32, nullptr);
        note(ui, p == Presence::Provisioning
                     ? "Provisioning… your wallet is being created."
                     : "Loading wallet…");
        cui_dialog_end(ui);
        return;
    }
    if (p == Presence::Unavailable || p == Presence::AddressUnreadable) {
        note(ui, "Wallet unavailable — the wallet service cannot be "
                 "reached from this build. No balance is shown.");
        if (actionRow(ui, "Close", false)) closeWallet(state);
        cui_dialog_end(ui);
        return;
    }
    if (p == Presence::Missing) {
        cui_heading(ui, "No wallet yet", 3);
        note(ui, "This account has no wallet. Creating one is not "
                 "built yet in this version.");
        if (actionRow(ui, "Close", false)) closeWallet(state);
        cui_dialog_end(ui);
        return;
    }
    // Ready: card (L3). The card-fold animation and drag-on stickers
    // are decorative and deferred in CUI (see report); the card click
    // -> Receive behaviour is kept.
    cui_heading(ui, "Wallet", 2);
    cui_box card{};
    card.dir = CUI_ROW;
    card.width = CUI_FILL;
    card.gap = 8;
    cui_row_begin(ui, &card);
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 2;
    cui_column_begin(ui, &col);
    cui_label(ui, balanceLine(state).c_str());
    noteStr(ui, "Address: " + shortAddress(state.data.address));
    cui_box_end(ui);
    if (smallButton(ui, "QR")) state.screen = WalletScreen::Receive;
    cui_box_end(ui);
    if (smallButton(ui, "Show address & QR (Receive)"))
        state.screen = WalletScreen::Receive;
    // Action pills (controls 2–3).
    cui_box pills{};
    pills.dir = CUI_ROW;
    pills.width = CUI_FILL;
    pills.gap = 8;
    cui_row_begin(ui, &pills);
    bool readOnly = state.data.mode != DeviceMode::Full &&
                    state.data.mode != DeviceMode::Unknown;
    if (smallButton(ui, "Add funds")) state.screen = WalletScreen::Receive;
    if (smallButton(ui, "Send", readOnly)) {
        state.recipientAddress.clear();
        state.screen = WalletScreen::SendRecipient;
    }
    cui_box_end(ui);
    if (readOnly)
        note(ui, "Read-only wallet — sending and signing are disabled.");
    // Latest send (journalled, wallet.md §7 item 8): tx hash + state.
    // Submitted is shown only when the transaction confirmed;
    // Pending means the outcome is still unknown.
    if (state.sendOutcome == SendOutcome::Submitted) {
        cui_separator(ui);
        noteStr(ui, "Last send: confirmed" +
                        (state.sendTxId.empty()
                             ? std::string("")
                             : " — tx " + state.sendTxId));
    } else if (state.sendOutcome == SendOutcome::Pending) {
        cui_separator(ui);
        note(ui, "Last send: pending — outcome unknown.");
        if (!state.sendMsgHash.empty())
            noteStr(ui, "Message hash: " + state.sendMsgHash);
    }
    cui_separator(ui);
    // Info island (L2.7).
    if (!state.backupEnabled && !state.protectRowDismissed) {
        if (actionRow(ui, "Protect your account — back up your recovery "
                          "phrase",
                      false))
            state.screen = WalletScreen::BackupHub;
        if (smallButton(ui, "Dismiss protect row"))
            state.protectRowDismissed = true;
    }
    if (readOnly)
        note(ui, "Read-only mode: this device cannot sign. Restore a "
                 "full wallet to send.");
    if (!state.parkedWallets.empty()) {
        if (actionRow(ui, "Another wallet is parked on this device — "
                          "resolve conflict",
                      false))
            state.screen = WalletScreen::Conflict;
    }
    drawPanelMenu(ui, state, mock);
    cui_separator(ui);
    // Tabs (control 6): Collectibles tab only when collectibles exist.
    bool hasCol = state.data.hasCollectibles();
    if (hasCol) {
        const char *tabs[] = {"Transactions", "Collectibles"};
        (void)cui_tabs_ex(ui, "wallet-tabs", tabs, 2, &state.panelTab,
                          nullptr);
    } else {
        cui_heading(ui, "Transactions", 3);
    }
    if (hasCol && state.panelTab == 1) {
        note(ui, "Collectibles (tap one to preview):");
        for (size_t i = 0; i < state.data.collectibles.size(); i++) {
            const auto &c = state.data.collectibles[i];
            std::string label = c.name + " — " + c.kind;
            if (c.onSale) label += " (on sale)";
            if (actionRow(ui, label.c_str(), false)) {
                state.selectedCollectible = (int)i;
                state.screen = WalletScreen::CollectiblePreview;
            }
        }
        cui_dialog_end(ui);
        return;
    }
    // History list with date grouping (control 7) + hidden-below strip.
    int hidden = 0;
    std::string lastDate;
    bool any = false;
    for (size_t i = 0; i < state.data.history.size(); i++) {
        const auto &tx = state.data.history[i];
        if (tx.amountNano < kWalletMinTransferNano) {
            hidden++;
            continue;
        }
        any = true;
        if (tx.date != lastDate) {
            lastDate = tx.date;
            cui_heading(ui, tx.date.c_str(), 4);
        }
        std::string sign = tx.incoming ? "+" : "-";
        std::string label = sign + tonDecimal(tx.amountNano) + " TON";
        if (!tx.comment.empty()) label += " — " + tx.comment;
        if (tx.isCollectible && !tx.giftName.empty())
            label += " (" + tx.giftName + ")";
        label += " · " + tx.status;
        if (actionRow(ui, label.c_str(), false)) {
            state.selectedTx = (int)i;
            state.txOpenedFromOutside = false;
            state.screen = WalletScreen::TxDetails;
        }
    }
    if (hidden > 0)
        noteStr(ui, "Transactions below 0.1 TON are hidden (" +
                        std::to_string(hidden) + " hidden).");
    if (!any) {
        // About face (L2.5): three feature entries, empty history.
        cui_heading(ui, "About this wallet", 3);
        note(ui, "Instant transfers — send TON to any Telegram user or "
                 "address.");
        note(ui, "Fees — transfers carry a network fee; gasless "
                 "transfers are not available in this build.");
        note(ui, "On-chain — balances and history come from the TON "
                 "blockchain, not from Telegram's servers.");
    }
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Close")) closeWallet(state);
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- receive L6
void drawWalletReceive(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Add funds", kWalletWideWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    if (mock) note(ui, "Mock wallet — demo address, not a real wallet.");
    if (state.data.address.empty()) {
        note(ui, "Address unavailable — the wallet is not ready.");
        if (actionRow(ui, "Back to wallet", false))
            state.screen = WalletScreen::Panel;
        cui_dialog_end(ui);
        return;
    }
    // QR of the address (regenerated when the address changes).
    qr::Matrix m;
    if (qr::encode(state.data.address, qr::Level::M, m)) {
        kit::qrImage(ui, m, state.data.address, 200, state.qrCache);
        if (smallButton(ui, "Copy QR image (tap)")) {
            state.toast = "QR copy needs the platform clipboard image "
                          "path — address copied instead.";
            cui_set_clipboard_text(ui, state.data.address.c_str());
        }
    } else {
        note(ui, "QR code could not be encoded for this address.");
    }
    cui_code(ui, groupAddress4(state.data.address).c_str());
    note(ui, "Tap the address to copy it.");
    if (smallButton(ui, "Copy address")) {
        cui_set_clipboard_text(ui, state.data.address.c_str());
        state.toast = "Address copied.";
    }
    cui_separator(ui);
    cui_heading(ui, "Buy TON", 3);
    note(ui, "No on-ramp provider is available in this build — the "
             "provider resolves server-side and no provider URL is "
             "faked here (wallet.md §3 control 4).");
    if (smallButton(ui, "Buy TON", true)) (void)0;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet"))
        state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- send L5
void runTonNameLookup(WalletUiState &state, bool mock) {
    std::string q = state.recipientSearch;
    if (q.empty()) {
        state.tonNameState = TonNameState::Idle;
        return;
    }
    bool looksLikeName = q.find(' ') == std::string::npos &&
                         q.find("EQ") != 0;
    if (!looksLikeName) {
        state.tonNameState = TonNameState::Idle;
        return;
    }
    state.tonNameState = TonNameState::Resolving;
    if (!mock) {
        state.tonNameState = TonNameState::Error;
        return;
    }
    std::string addr;
    if (mockTonNameLookup(q, addr)) {
        state.recipientAddress = addr;
        state.recipientTonName = q;
        state.recipientName = q;
        state.tonNameState = TonNameState::Resolved;
    } else {
        state.tonNameState = TonNameState::NotFound;
    }
}

void drawSendRecipient(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Send — choose recipient", kWalletPanelWidth,
                     open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    cui_input_opts io{};
    io.label = "Search people, addresses, or a TON name";
    io.placeholder = "Name, address, or name.ton";
    io.autofocus = true;
    int flags = cui_input_ex(ui, "wallet-recipient-search",
                             state.recipientSearch,
                             sizeof state.recipientSearch, &io);
    if (flags & CUI_SUBMITTED) runTonNameLookup(state, mock);
    if (flags & CUI_CHANGED) {
        // Live re-resolution is debounced in tdesktop (500 ms); here
        // the lookup runs on Enter to avoid a lookup per keystroke.
        state.tonNameState = TonNameState::Idle;
    }
    switch (state.tonNameState) {
        case TonNameState::Resolving:
            note(ui, "Resolving TON name…");
            break;
        case TonNameState::Resolved:
            noteStr(ui, "Resolved: " + state.recipientTonName + " → " +
                            shortAddress(state.recipientAddress));
            if (actionRow(ui, "Send to this address", true))
                state.screen = WalletScreen::Send;
            break;
        case TonNameState::NotFound:
            note(ui, "TON name not found.");
            break;
        case TonNameState::Error:
            note(ui, "TON-name lookup needs the wallet engine — "
                     "unavailable in this build.");
            break;
        case TonNameState::Idle:
            break;
    }
    // Typed raw address.
    std::string q = state.recipientSearch;
    if (!q.empty() && q.find("EQ") == 0) {
        if (wallet::isValidTonAddress(q)) {
            if (actionRow(ui, "Send to this address", true)) {
                state.recipientAddress = q;
                state.recipientName.clear();
                state.recipientTonName.clear();
                state.screen = WalletScreen::Send;
            }
        } else {
            note(ui, "That address does not look like a valid TON "
                     "address.");
        }
    }
    cui_separator(ui);
    cui_heading(ui, "Recent recipients", 3);
    bool any = false;
    for (const auto &r : state.recentRecipients) {
        std::string query = foldAscii(state.recipientSearch);
        if (!query.empty() &&
            foldAscii(r.name).find(query) == std::string::npos &&
            foldAscii(r.address).find(query) == std::string::npos &&
            foldAscii(r.tonName).find(query) == std::string::npos)
            continue;
        any = true;
        std::string label = r.name;
        if (!r.tonName.empty()) label += " (" + r.tonName + ")";
        label += " — " + shortAddress(r.address);
        if (actionRow(ui, label.c_str(), false)) {
            state.recipientName = r.name;
            state.recipientAddress = r.address;
            state.recipientTonName = r.tonName;
            state.screen = WalletScreen::Send;
        }
    }
    if (!any) note(ui, "No recent recipients match.");
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet"))
        state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void refreshSendAmount(WalletUiState &state, bool mock) {
    std::string err;
    int64_t nano = 0;
    bool ok;
    if (state.amountInFiat) {
        ok = parseFiatAmount(state.amountFiatBuf, state.data.fiatRate,
                             nano, err);
    } else {
        ok = parseTonAmount(state.amountTonBuf, nano, err);
    }
    if (!ok) {
        state.amountNano = 0;
        state.amountError = err;
        return;
    }
    state.amountNano = nano;
    state.amountError =
        sendAmountError(nano, state.data.balanceNano, state.feeNano);
    state.feeNano = mock ? estimateFeeNano(nano) : -1;
}

void drawSendBox(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    std::string title = state.recipientName.empty()
                            ? "Send"
                            : "Send to " + state.recipientName;
    if (!beginDialog(ui, title.c_str(), kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    // Recipient card (L5).
    labelRow(ui, "To",
             state.recipientName.empty()
                 ? shortAddress(state.recipientAddress)
                 : state.recipientName + " — " +
                       shortAddress(state.recipientAddress));
    if (smallButton(ui, "Change recipient"))
        state.screen = WalletScreen::SendRecipient;
    if (smallButton(ui, "Add comment")) {
        if (commentTooLong(state.commentBuf))
            state.toast = "Comment is too long.";
        state.screen = WalletScreen::SendComment;
    }
    cui_separator(ui);
    // Dual TON/fiat amount field with swap (control 8).
    if (state.amountInFiat) {
        cui_input_opts io{};
        io.label = "Amount (fiat)";
        io.placeholder = "0.00";
        io.suffix = state.currency.c_str();
        io.error = state.amountError.empty() ? nullptr
                                             : state.amountError.c_str();
        if (cui_input_ex(ui, "wallet-amount-fiat", state.amountFiatBuf,
                         sizeof state.amountFiatBuf, &io) &
            CUI_CHANGED)
            refreshSendAmount(state, mock);
        if (state.data.fiatRate > 0 && state.amountNano > 0)
            noteStr(ui, "≈ " + tonDecimal(state.amountNano) + " TON");
    } else {
        cui_input_opts io{};
        io.label = "Amount (TON)";
        io.placeholder = "0.0";
        io.suffix = "TON";
        io.error = state.amountError.empty() ? nullptr
                                             : state.amountError.c_str();
        if (cui_input_ex(ui, "wallet-amount-ton", state.amountTonBuf,
                         sizeof state.amountTonBuf, &io) &
            CUI_CHANGED)
            refreshSendAmount(state, mock);
        if (state.data.fiatRate > 0 && state.amountNano > 0)
            noteStr(ui, "≈ " + wallet::formatFiat(state.amountNano,
                                                  state.data.fiatRate,
                                                  state.currency));
        else if (state.amountNano > 0)
            note(ui, "Fiat equivalent unavailable (no rate).");
    }
    if (smallButton(ui, state.amountInFiat ? "Swap to TON" : "Swap to fiat"))
        state.amountInFiat = !state.amountInFiat;
    labelRow(ui, "Fee", feeLabel(state));
    if (state.feeNano < 0)
        note(ui, "Live fee estimation is not built yet in this "
                 "version.");
    if (!state.commentBuf[0]) {
        note(ui, "No comment.");
    } else {
        noteStr(ui, std::string("Comment: ") + state.commentBuf +
                        (state.commentEncrypted ? " (encrypted)" : ""));
    }
    // Send button labelled with the amount (control 23). Sending
    // requires a vault unlock, held at most 60 s in tdesktop; here the
    // unlock screen is the gate.
    std::string sendLabel = "Send";
    if (state.amountNano > 0)
        sendLabel += " " + tonDecimal(state.amountNano) + " TON";
    bool disabled = !state.amountError.empty() || state.amountNano <= 0;
    if (state.data.mode != wallet::DeviceMode::Full &&
        state.data.mode != wallet::DeviceMode::Unknown) {
        disabled = true;
        note(ui, "Read-only wallet — sending is disabled.");
    }
    if (actionRow(ui, sendLabel.c_str(), true, disabled)) {
        if (!state.vaultUnlocked &&
            state.vaultKind == VaultKind::Passcode) {
            state.unlockReturnToSend = true;
            state.screen = WalletScreen::Unlock;
        } else {
            state.confirmedFeeNano = state.feeNano;
            state.feeChanged = false;
            state.screen = WalletScreen::SendConfirm;
        }
    }
    if (state.sendOutcome == SendOutcome::NotSent && !state.sendMessage.empty())
        noteStr(ui, state.sendMessage);
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawSendConfirm(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Confirm send", kWalletPanelWidth, open)) return;
    if (!open) {
        state.screen = WalletScreen::Send;
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    labelRow(ui, "To",
             state.recipientName.empty()
                 ? shortAddress(state.recipientAddress)
                 : state.recipientName);
    labelRow(ui, "Amount", tonDecimal(state.amountNano) + " TON");
    labelRow(ui, "Network fee", feeLabel(state));
    int64_t total = state.amountNano + (state.feeNano > 0 ? state.feeNano : 0);
    labelRow(ui, "Total",
             state.feeNano < 0 ? tonDecimal(state.amountNano) + " TON + fee (unknown)"
                               : tonDecimal(total) + " TON");
    cui_input_opts io{};
    io.label = "Comment";
    io.placeholder = "Optional comment";
    io.error = commentTooLong(state.commentBuf) ? "Comment is too long."
                                                : nullptr;
    (void)cui_input_ex(ui, "wallet-confirm-comment", state.commentBuf,
                       sizeof state.commentBuf, &io);
    if (state.commentEncrypted)
        note(ui, "Encrypted comment (lock indicator: the comment is "
                 "encrypted for the recipient).");
    // Gasless: the gasless message layout is unverified, so no
    // gasless BOC is ever built. A gasless-eligible send goes as a
    // regular paid transfer — said here, before the user confirms,
    // never silently.
    if (state.hasGaslessTerms &&
        state.gaslessTerms.eligible(state.amountNano))
        note(ui, "Gasless (free) transfer is unavailable in this "
                 "build — this send goes as a regular paid transfer.");
    // Sequence number: the build needs a freshly fetched one. Start
    // the fetch from here when it never ran (live mode only); the
    // Confirm button stays disabled until it arrives.
    if (!mock && !state.walletSeqnoKnown && !state.walletSeqnoFetching &&
        state.seqnoError.empty())
        (void)requestWalletSeqno(state);
    if (!state.walletSeqnoKnown) {
        if (state.walletSeqnoFetching) {
            note(ui, "Fetching wallet sequence number…");
        } else if (!state.seqnoError.empty()) {
            noteStr(ui, "Sequence number: " + state.seqnoError);
            if (actionRow(ui, "Retry sequence-number fetch", false))
                (void)requestWalletSeqno(state);
        } else {
            note(ui, "The wallet sequence number is not known yet.");
        }
    }
    if (state.feeChanged || state.feeNano != state.confirmedFeeNano) {
        note(ui, "The fee changed since the quote — please confirm "
                 "again.");
        if (actionRow(ui, "Confirm new fee", true)) {
            state.confirmedFeeNano = state.feeNano;
            state.feeChanged = false;
        }
    } else {
        std::string label =
            "Confirm — send " + tonDecimal(state.amountNano) + " TON";
        if (actionRow(ui, label.c_str(), true, !state.walletSeqnoKnown)) {
            // The real signer (Worker B), loaded from the recovery
            // phrase imported into this session; with no phrase
            // loaded — or the demo phrase — the load refuses and
            // nothing is built, signed or submitted.
#if defined(TELIM_WALLET_REAL_SEND)
            std::string loadError;
            std::optional<wallet::WalletSigner> signerOpt =
                loadStateSigner(state, loadError);
            if (!signerOpt) {
                state.sendOutcome = SendOutcome::NotSent;
                state.sendMessage = loadError;
                state.toast = loadError;
                state.screen = WalletScreen::SendConfirm;
            } else {
                SendOutcome o = submitSend(state, *signerOpt);
                if (o == SendOutcome::Pending ||
                    o == SendOutcome::Submitted) {
                    state.screen = WalletScreen::Panel;
                } else {
                    // Refused: stay on the confirm box and show the
                    // honest refusal; the send box underneath stays
                    // open.
                    state.screen = WalletScreen::SendConfirm;
                }
            }
#else
            wallet::StubSigner signer;
            SendOutcome o = submitSend(state, signer);
            if (o == SendOutcome::Pending ||
                o == SendOutcome::Submitted) {
                state.screen = WalletScreen::Panel;
            } else {
                // Refused: stay on the confirm box and show the honest
                // refusal; the send box underneath stays open.
                state.screen = WalletScreen::SendConfirm;
            }
#endif
        }
    }
    if (state.sendOutcome == SendOutcome::NotSent && !state.sendMessage.empty())
        noteStr(ui, state.sendMessage);
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to send")) state.screen = WalletScreen::Send;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawSendComment(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Add comment", kWalletPanelWidth, open)) return;
    if (!open) {
        state.screen = WalletScreen::Send;
        cui_dialog_end(ui);
        return;
    }
    int privacy = state.commentEncrypted ? 1 : 0;
    const char *privacyItems[] = {"Public comment", "Encrypted comment"};
    (void)cui_radio_group(ui, "wallet-comment-privacy", privacyItems, 2,
                          &privacy);
    state.commentEncrypted = privacy == 1;
    if (state.commentEncrypted)
        note(ui, "An encrypted comment needs the recipient's public "
                 "key, which is unavailable in this build — the comment "
                 "will be sent public unless the key becomes available.");
    cui_input_opts io{};
    io.label = "Comment";
    io.placeholder = "Write a comment…";
    (void)cui_textarea_ex(ui, "wallet-comment-text", state.commentBuf,
                          sizeof state.commentBuf, &io);
    noteStr(ui, "Length: " + std::to_string(std::strlen(state.commentBuf)) +
                    " / " + std::to_string(kWalletCommentMaxChars));
    if (commentTooLong(state.commentBuf))
        note(ui, "Comment is too long — shorten it.");
    (void)mock;
    if (actionRow(ui, "Save comment", true, commentTooLong(state.commentBuf))) {
        if (state.commentEncrypted) {
            // No recipient key in this build: fall back to public and
            // say so, rather than pretending it was encrypted.
            state.commentEncrypted = false;
            state.toast = "Encrypted comment unavailable — saved as a "
                          "public comment.";
        }
        state.screen = WalletScreen::Send;
    }
    if (smallButton(ui, "Cancel")) state.screen = WalletScreen::Send;
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- details L7
void drawTxDetails(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Transaction details", kWalletWideWidth, open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    int idx = state.selectedTx;
    if (idx < 0 || idx >= (int)state.data.history.size()) {
        note(ui, "Transaction not found.");
        if (actionRow(ui, "Back to wallet", false))
            state.screen = WalletScreen::Panel;
        cui_dialog_end(ui);
        return;
    }
    const auto &tx = state.data.history[idx];
    std::string sign = tx.incoming ? "+" : "-";
    cui_heading(ui, (sign + tonDecimal(tx.amountNano) + " TON").c_str(), 2);
    if (state.data.fiatRate > 0)
        noteStr(ui, wallet::formatFiat(tx.amountNano, state.data.fiatRate,
                                       state.currency));
    if (tx.isCollectible && !tx.giftName.empty())
        noteStr(ui, "On-chain gift: " + tx.giftName);
    // Comment bubble; encrypted comments show a locked cover (L7).
    if (tx.comment.empty()) {
        note(ui, "No comment.");
    } else {
        noteStr(ui, "Comment: " + tx.comment);
    }
    if (smallButton(ui, "Decrypt comment (locked cover)")) {
        state.toast = "Comment decryption needs the vault key — "
                      "unavailable in this build.";
    }
    cui_separator(ui);
    labelRow(ui, "Sender", tx.incoming ? shortAddress(tx.address) : "You");
    labelRow(ui, "Recipient",
             tx.incoming ? "You" : shortAddress(tx.address));
    labelRow(ui, "Address", shortAddress(tx.address));
    labelRow(ui, "Date", tx.date);
    labelRow(ui, "Fee",
             tx.feeNano > 0 ? wallet::formatTon(tx.feeNano) : "unknown");
    labelRow(ui, "Status", tx.status);
    if (tx.status == "Failed" || tx.status == "failed")
        labelRow(ui, "Reason", "Failure reason is not carried by the "
                                "history records in this build.");
    cui_separator(ui);
    note(ui, "Open in explorer needs a trace id — the history records "
             "in this build carry none, so no explorer link is shown.");
    if (smallButton(ui, "How it works")) state.screen = WalletScreen::HowItWorks;
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, state.txOpenedFromOutside ? "Open wallet" : "OK")) {
        state.screen = WalletScreen::Panel;
        state.selectedTx = -1;
    }
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- collectibles L8
void drawCollectiblePreview(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Collectible", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    int idx = state.selectedCollectible;
    if (idx < 0 || idx >= (int)state.data.collectibles.size()) {
        note(ui, "Collectible not found.");
        if (actionRow(ui, "Back to wallet", false))
            state.screen = WalletScreen::Panel;
        cui_dialog_end(ui);
        return;
    }
    const auto &c = state.data.collectibles[idx];
    cui_heading(ui, c.name.c_str(), 2);
    labelRow(ui, "Kind", c.kind);
    labelRow(ui, "Address", shortAddress(c.address));
    note(ui, "Media preview is not rendered in this build — the "
             "collectible media resolver is part of the data-layer "
             "track.");
    if (c.onSale)
        note(ui, "This collectible is listed for sale on-chain.");
    if (actionRow(ui, "Send", true))
        state.screen = WalletScreen::CollectibleTransfer;
    if (cui_checkbox_ex(ui, "Show in Gifts", &state.showInGifts, nullptr))
        (void)0;
    if (c.onSale) {
        cui_separator(ui);
        cui_heading(ui, "On-chain sale", 3);
        note(ui, "List / delist / reprice / buy / offer actions need "
                 "the signing engine — shown disabled, never faked.");
        if (smallButton(ui, "Make offer", true)) (void)0;
        if (smallButton(ui, "Buy", true)) (void)0;
        if (smallButton(ui, "Delist", true)) (void)0;
    }
    // Move to My Gifts row (L8) with refusal/shortfall/blocked states.
    cui_separator(ui);
    if (actionRow(ui, "Move to My Gifts", false)) {
        if (state.data.balanceNano < kCollectibleTransferAttachedNano) {
            state.giftMoveState = GiftMoveState::Shortfall;
        } else {
            // The move is a signed NFT transfer; the real signer
            // (Worker B) is loaded from the recovery phrase
            // imported into this session, else the stub refuses
            // honestly (see the file header).
#if defined(TELIM_WALLET_REAL_SEND)
            std::string loadError;
            std::optional<wallet::WalletSigner> signerOpt =
                loadStateSigner(state, loadError);
            if (!signerOpt) {
                state.giftMoveState = GiftMoveState::Refused;
                state.toast = loadError;
            } else {
                submitCollectibleMove(state, *signerOpt);
            }
#else
            wallet::StubSigner signer;
            submitCollectibleMove(state, signer);
#endif
        }
    }
    switch (state.giftMoveState) {
        case GiftMoveState::Shortfall:
            note(ui, "Shortfall: moving this gift needs 0.05 TON "
                     "attached, which exceeds the balance.");
            break;
        case GiftMoveState::Refused:
            note(ui, "Move refused: the signing engine is not "
                     "available — nothing was moved.");
            break;
        case GiftMoveState::Blocked:
            note(ui, "This gift cannot be moved (blocked).");
            break;
        case GiftMoveState::Pending:
            note(ui, "Move submitted — outcome unknown, shown as "
                     "pending.");
            break;
        case GiftMoveState::None:
            break;
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawCollectibleTransfer(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Transfer collectible", kWalletPanelWidth, open))
        return;
    if (!open) {
        state.screen = WalletScreen::CollectiblePreview;
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    int idx = state.selectedCollectible;
    if (idx < 0 || idx >= (int)state.data.collectibles.size()) {
        note(ui, "Collectible not found.");
        cui_dialog_end(ui);
        return;
    }
    const auto &c = state.data.collectibles[idx];
    labelRow(ui, "Collectible", c.name);
    labelRow(ui, "Attached TON",
             tonDecimal(kCollectibleTransferAttachedNano) + " TON");
    cui_input_opts io{};
    io.label = "Recipient address";
    io.placeholder = "EQ…";
    (void)cui_input_ex(ui, "wallet-collectible-recipient",
                       state.collectibleRecipient,
                       sizeof state.collectibleRecipient, &io);
    std::string err;
    if (state.collectibleRecipient[0] &&
        !wallet::isValidTonAddress(state.collectibleRecipient))
        err = "That address does not look like a valid TON address.";
    if (!err.empty()) noteStr(ui, err);
    (void)mock;
    if (actionRow(ui, "Transfer collectible", true, !err.empty() ||
                       !state.collectibleRecipient[0])) {
        wallet::StubSigner signer;
        std::string payload, out, message;
        SignOutcome o = mapSignResult(signer.sign(payload, out), message);
        (void)o;
        state.collectibleTransferError = message;
        state.toast = message;
    }
    if (!state.collectibleTransferError.empty())
        noteStr(ui, state.collectibleTransferError);
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back"))
        state.screen = WalletScreen::CollectiblePreview;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- staking L9
void drawStakingIntro(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Staking", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    cui_heading(ui, "Stake TON and earn", 3);
    note(ui, "Earn rewards on staked TON.");
    note(ui, "Withdraw any time — unstaking takes effect after the "
             "pending period.");
    (void)mock;
    if (state.stakedNano > 0) {
        if (actionRow(ui, "View your stake", true))
            state.screen = WalletScreen::YourStake;
    } else {
        if (actionRow(ui, "Stake", true))
            state.screen = WalletScreen::StakingAmount;
    }
    if (smallButton(ui, "Understood")) state.screen = WalletScreen::Panel;
    cui_dialog_end(ui);
}

void drawStakingAmount(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Stake amount", kWalletPanelWidth, open)) return;
    if (!open) {
        state.screen = WalletScreen::StakingIntro;
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    cui_input_opts io{};
    io.label = "Amount to stake (TON)";
    io.placeholder = "0.0";
    io.suffix = "TON";
    io.error = state.stakeError.empty() ? nullptr : state.stakeError.c_str();
    if (cui_input_ex(ui, "wallet-stake-amount", state.stakeAmountBuf,
                     sizeof state.stakeAmountBuf, &io) &
        CUI_CHANGED)
        state.stakeError.clear();
    if (smallButton(ui, "Stake all")) {
        int64_t all = state.data.balanceNano - kStakingGasReserveNano;
        if (all < 0) all = 0;
        std::snprintf(state.stakeAmountBuf, sizeof state.stakeAmountBuf,
                      "%s", tonDecimal(all).c_str());
        state.stakeError.clear();
    }
    std::string err;
    int64_t nano = 0;
    bool ok = parseTonAmount(state.stakeAmountBuf, nano, err);
    if (ok) {
        noteStr(ui, "Yearly return (est., " +
                        std::to_string(kMockStakingAprPercent) +
                        "% APR, mock): " +
                        tonDecimal(stakingYearlyNano(
                            nano, kMockStakingAprPercent)) +
                        " TON");
        if (nano < kStakingMinNano)
            state.stakeError = "Stake is too small (minimum 1 TON).";
        else if (nano > state.data.balanceNano - kStakingGasReserveNano)
            state.stakeError =
                "Over-staking: keep 0.05 TON back for gas.";
        else
            state.stakeError.clear();
    } else if (state.stakeAmountBuf[0]) {
        state.stakeError = err;
    }
    note(ui, "Gas minimums: 0.05 TON is kept back for network fees.");
    bool disabled = !ok || !state.stakeError.empty();
    if (actionRow(ui, "Stake", true, disabled)) {
        if (mock) {
            state.stakedNano += nano;
            state.toast = "Staked (mock) — no on-chain transaction.";
            state.screen = WalletScreen::YourStake;
        } else {
            state.stakeError = "Staking needs the signing engine — "
                               "unavailable in this build.";
        }
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back")) state.screen = WalletScreen::StakingIntro;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawYourStake(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Your stake", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    labelRow(ui, "Staked", tonDecimal(state.stakedNano) + " TON");
    labelRow(ui, "Yearly rate",
             std::to_string(kMockStakingAprPercent) + "% (mock APR)");
    labelRow(ui, "Yearly return (est.)",
             tonDecimal(stakingYearlyNano(state.stakedNano,
                                          kMockStakingAprPercent)) +
                 " TON");
    if (actionRow(ui, "Stake more", true))
        state.screen = WalletScreen::StakingAmount;
    if (actionRow(ui, "Unstake", false)) {
        state.stakePending = true;
        state.stakePendingStale = false;
        state.screen = WalletScreen::StakingPending;
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawStakingPending(cui_ctx *ui, WalletUiState &state, bool mock) {
    // Auto-closes when stale (L9: CloseWhenStale).
    if (state.stakePendingStale) {
        state.stakePending = false;
        state.stakePendingStale = false;
        state.toast = "Pending unstake is stale — closed.";
        state.screen = WalletScreen::Panel;
        return;
    }
    bool open = true;
    if (!beginDialog(ui, "Pending unstake", kWalletPanelWidth, open))
        return;
    if (!open) {
        state.screen = WalletScreen::Panel;
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    labelRow(ui, "Status", "Pending");
    labelRow(ui, "Amount", tonDecimal(state.stakedNano) + " TON");
    note(ui, "Your unstake is pending. It closes automatically when "
             "it goes stale.");
    if (mock && smallButton(ui, "Simulate staleness (mock)"))
        state.stakePendingStale = true;
    (void)mock;
    if (actionRow(ui, "OK", true)) {
        state.stakePending = false;
        state.screen = WalletScreen::Panel;
    }
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- phrase L10
void drawPhraseWarning(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Recovery phrase", kWalletPanelWidth, open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    cui_heading(ui, "Before you see your phrase", 3);
    note(ui, "1. Never share these words with anyone.");
    note(ui, "2. Telegram support will never ask for them.");
    note(ui, "3. Anyone with these words can steal your wallet.");
    (void)mock;
    if (actionRow(ui, "Show recovery phrase", true)) {
        state.phraseWarningAccepted = true;
        state.screen = WalletScreen::PhraseReveal;
    }
    if (smallButton(ui, "Cancel")) state.screen = WalletScreen::Panel;
    cui_dialog_end(ui);
}

void drawPhraseReveal(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Recovery phrase", kWalletPanelWidth, open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    if (!mock) {
        note(ui, "Phrase reveal needs the vault key store — "
                 "unavailable in this build. No words are shown.");
        if (actionRow(ui, "Back to wallet", false))
            state.screen = WalletScreen::Panel;
        cui_dialog_end(ui);
        return;
    }
    note(ui, "DEMO phrase — test words only. Never use these for a "
             "real wallet, and never enter a real phrase here.");
    for (int r = 0; r < 6; r++) {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        cui_row_begin(ui, &row);
        for (int c = 0; c < 4; c++) {
            int i = r * 4 + c;
            std::string cell = std::to_string(i + 1) + ". " +
                               state.phraseWords[i];
            cui_text_ex(ui, cell.c_str(), nullptr);
        }
        cui_box_end(ui);
    }
    if (smallButton(ui, "Copy demo phrase")) {
        std::string all;
        for (int i = 0; i < 24; i++) {
            if (i) all += ' ';
            all += state.phraseWords[i];
        }
        cui_set_clipboard_text(ui, all.c_str());
        state.toast = "Demo phrase copied.";
    }
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Done")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawBackupHub(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Keys & backup", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    labelRow(ui, "Server backup (Walt)",
             state.backupEnabled ? "Enabled" : "Disabled");
    if (actionRow(ui, "Show recovery phrase", true)) {
        state.phraseWarningAccepted = false;
        state.screen = WalletScreen::PhraseWarning;
    }
    if (state.backupEnabled) {
        if (actionRow(ui, "Disable backup", false))
            state.screen = WalletScreen::BackupDisable;
        if (actionRow(ui, "Rotate phrase (new phrase)", false)) {
            // Rotation fee quote uses a deliberately broken signature
            // in tdesktop so it can never be broadcast (wallet.md
            // §7.10); here there is no engine at all, so the quote
            // itself is unavailable.
            state.toast = "Rotation needs the signing engine — the fee "
                          "quote is unavailable in this build.";
        }
    } else {
        if (actionRow(ui, "Enable backup", true))
            state.screen = WalletScreen::BackupPhrase;
    }
    note(ui, "Backup top-up alerts need the live backup balance — not "
             "available in this build.");
    if (actionRow(ui, "Replace wallet", false))
        state.screen = WalletScreen::Replace;
    if (actionRow(ui, "Import a wallet", false))
        state.screen = WalletScreen::Import;
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawBackupPhrase(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Enable backup — new phrase", kWalletPanelWidth,
                     open))
        return;
    if (!open) {
        state.screen = WalletScreen::BackupHub;
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    if (!mock) {
        note(ui, "Backup needs the server backup flow — unavailable in "
                 "this build.");
        if (actionRow(ui, "Back", false)) state.screen = WalletScreen::BackupHub;
        cui_dialog_end(ui);
        return;
    }
    note(ui, "DEMO phrase — test words only. Write these down, then "
             "answer the quiz to enable backup.");
    for (int r = 0; r < 6; r++) {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        cui_row_begin(ui, &row);
        for (int c = 0; c < 4; c++) {
            int i = r * 4 + c;
            cui_text_ex(ui, (std::to_string(i + 1) + ". " +
                             std::string(state.phraseWords[i])).c_str(),
                        nullptr);
        }
        cui_box_end(ui);
    }
    if (actionRow(ui, "Continue to quiz", true))
        state.screen = WalletScreen::BackupQuiz;
    if (smallButton(ui, "Cancel")) state.screen = WalletScreen::BackupHub;
    cui_dialog_end(ui);
}

void drawBackupQuiz(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Backup quiz", kWalletPanelWidth, open)) return;
    if (!open) {
        state.screen = WalletScreen::BackupPhrase;
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    if (!mock) {
        note(ui, "Quiz unavailable — backup needs the server flow.");
        cui_dialog_end(ui);
        return;
    }
    note(ui, "Type the requested words to prove you saved the phrase.");
    for (int q = 0; q < 3; q++) {
        char label[64];
        std::snprintf(label, sizeof label, "Word #%d",
                      state.quizIndices[q] + 1);
        cui_input_opts io{};
        io.label = label;
        (void)cui_input_ex(ui, label, state.quizAnswers[q],
                           sizeof state.quizAnswers[q], &io);
    }
    if (!state.quizError.empty()) noteStr(ui, state.quizError);
    if (actionRow(ui, "Check answers", true)) {
        bool ok = true;
        for (int q = 0; q < 3; q++) {
            if (foldAscii(state.quizAnswers[q]) !=
                foldAscii(state.phraseWords[state.quizIndices[q]])) {
                ok = false;
                break;
            }
        }
        if (ok) {
            state.backupEnabled = true;
            state.quizError.clear();
            state.toast = "Backup enabled (mock).";
            state.screen = WalletScreen::BackupHub;
        } else {
            state.quizError = "One or more words are wrong — try again.";
        }
    }
    if (smallButton(ui, "Back")) state.screen = WalletScreen::BackupPhrase;
    cui_dialog_end(ui);
}

void drawBackupDisable(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Disable backup", kWalletPanelWidth, open)) return;
    if (!open) {
        state.screen = WalletScreen::BackupHub;
        cui_dialog_end(ui);
        return;
    }
    note(ui, "Disabling backup removes the server-side copy of your "
             "recovery phrase. Your local wallet is unaffected, but "
             "make sure you have the phrase saved elsewhere.");
    (void)mock;
    if (actionRow(ui, "Disable backup", false)) {
        // Disabling needs cloud-password proof in tdesktop; here the
        // proof flow is unavailable, so the disable is recorded
        // locally as a mock state change only.
        state.backupEnabled = false;
        state.toast = "Backup disabled (mock — cloud-password proof "
                      "unavailable in this build).";
        state.screen = WalletScreen::BackupHub;
    }
    if (smallButton(ui, "Cancel")) state.screen = WalletScreen::BackupHub;
    cui_dialog_end(ui);
}

void drawImport(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Import wallet", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    note(ui, "Paste your 24-word recovery phrase. Spelling is checked "
             "against the TON recovery wordlist. The phrase is kept "
             "in this session's memory only — it is never written to "
             "disk — and enables signing until the wallet closes.");
    cui_input_opts io{};
    io.label = "Recovery phrase (24 words)";
    io.placeholder = "word word word …";
    (void)cui_textarea_ex(ui, "wallet-import-phrase", state.importBuf,
                          sizeof state.importBuf, &io);
    std::vector<std::string> words = splitPhraseWords(state.importBuf);
    std::string err = validateImportWords(words);
    state.importWellFormed = err.empty() && !words.empty();
    if (!words.empty() && !err.empty()) noteStr(ui, err);
    if (actionRow(ui, "Import wallet", true, !state.importWellFormed)) {
        // The signing engine is in the tree now: a well-formed
        // phrase loads signing keys for this session. A passworded
        // phrase cannot be loaded yet (see loadStateSigner).
        std::string importError;
        if (applyImportWords(state, words, importError)) {
            state.importError.clear();
            state.toast = "Wallet imported — signing is enabled for "
                          "this session.";
            state.screen = WalletScreen::Panel;
        } else {
            state.importError = importError;
            state.toast = state.importError;
        }
    }
    if (!state.importError.empty()) noteStr(ui, state.importError);
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawReplace(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Replace wallet", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    note(ui, "Replacing the wallet needs key authorisation and "
             "re-installs custody. Choose how to proceed:");
    if (actionRow(ui, "Create new wallet", true)) {
        state.toast = "Creating a wallet is not built yet in this "
                      "version.";
    }
    if (actionRow(ui, "Import existing wallet", false))
        state.screen = WalletScreen::Import;
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Cancel")) state.screen = WalletScreen::BackupHub;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawConflict(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Wallet conflict", kWalletPanelWidth, open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    note(ui, "These wallets are parked on this device. Dropping one "
             "lets the interrupted action run again.");
    if (state.parkedWallets.empty()) {
        note(ui, "No parked wallets — the conflict is resolved.");
    }
    for (size_t i = 0; i < state.parkedWallets.size(); i++) {
        labelRow(ui, "Parked wallet", shortAddress(state.parkedWallets[i]));
        std::string label = "Drop " + shortAddress(state.parkedWallets[i]) +
                            " and retry";
        if (actionRow(ui, label.c_str(), false)) {
            state.parkedWallets.erase(state.parkedWallets.begin() + (int)i);
            state.toast = "Parked wallet dropped (demo list).";
            break;
        }
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- unlock L11
void drawUnlock(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Unlock wallet", kWalletPanelWidth, open)) return;
    if (!open) {
        state.screen = WalletScreen::Panel;
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    if (state.vaultLocked) {
        note(ui, "Vault is locked.");
    }
    switch (state.vaultKind) {
        case VaultKind::Open:
            note(ui, "This vault has no passcode — unlocking silently.");
            state.vaultUnlocked = true;
            state.toast = "Vault unlocked.";
            state.screen = state.unlockReturnToSend
                               ? WalletScreen::Send
                               : WalletScreen::Panel;
            state.unlockReturnToSend = false;
            break;
        case VaultKind::Hardware:
            note(ui, "Hardware unlock (Touch ID / Windows Hello) is not "
                     "available on this Linux build — no OS provider "
                     "exists here.");
            if (actionRow(ui, "Use passcode instead", true)) {
                state.vaultKind = VaultKind::Passcode;
            }
            if (smallButton(ui, "Cancel"))
                state.screen = WalletScreen::Panel;
            break;
        case VaultKind::Passcode:
        case VaultKind::Unknown: {
            cui_input_opts io{};
            io.label = "Passcode";
            io.password = true;
            io.autofocus = true;
            io.error = state.passcodeError.empty()
                           ? nullptr
                           : state.passcodeError.c_str();
            int flags = cui_input_ex(ui, "wallet-unlock-passcode",
                                     state.passcodeBuf,
                                     sizeof state.passcodeBuf, &io);
            bool submit = (flags & CUI_SUBMITTED) != 0;
            if (actionRow(ui, "Unlock", true)) submit = true;
            if (submit) {
                if (mock) {
                    if (std::strlen(state.passcodeBuf) >= 4) {
                        state.vaultUnlocked = true;
                        state.vaultLocked = false;
                        state.passcodeAttempts = 0;
                        state.passcodeError.clear();
                        state.passcodeBuf[0] = '\0';
                        state.toast = "Vault unlocked (mock).";
                        state.screen = state.unlockReturnToSend
                                           ? WalletScreen::Send
                                           : WalletScreen::Panel;
                        state.unlockReturnToSend = false;
                    } else {
                        state.passcodeAttempts++;
                        state.passcodeError =
                            state.passcodeAttempts >= 5
                                ? "Too many attempts — try again later."
                                : "Wrong passcode.";
                    }
                } else {
                    state.passcodeError =
                        "Vault unlock needs the key store — unavailable "
                        "in this build.";
                }
            }
            if (!state.forgotConfirm) {
                if (smallButton(ui, "Forgot passcode"))
                    state.forgotConfirm = true;
            } else {
                note(ui, "Forgot your passcode? Resetting custody "
                         "removes the vault. This is only safe if you "
                         "have your recovery phrase backed up.");
                if (actionRow(ui, "I have my phrase — reset custody",
                              false)) {
                    state.toast = "Custody reset needs the key store — "
                                  "unavailable in this build.";
                    state.forgotConfirm = false;
                }
                if (smallButton(ui, "Back")) state.forgotConfirm = false;
            }
            break;
        }
    }
    (void)mock;
    cui_dialog_end(ui);
}

void drawPasscodeCreate(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Create passcode", kWalletPanelWidth, open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    cui_input_opts io{};
    io.label = "New passcode";
    io.password = true;
    io.error = state.passcodeError.empty() ? nullptr
                                           : state.passcodeError.c_str();
    (void)cui_input_ex(ui, "wallet-passcode-new", state.passcodeBuf,
                       sizeof state.passcodeBuf, &io);
    cui_input_opts io2{};
    io2.label = "Confirm passcode";
    io2.password = true;
    (void)cui_input_ex(ui, "wallet-passcode-confirm",
                       state.passcodeConfirmBuf,
                       sizeof state.passcodeConfirmBuf, &io2);
    (void)mock;
    if (actionRow(ui, "Save passcode", true)) {
        std::string err =
            validatePasscode(state.passcodeBuf, state.passcodeConfirmBuf);
        if (err.empty()) {
            state.vaultKind = VaultKind::Passcode;
            state.passcodeError.clear();
            state.passcodeBuf[0] = '\0';
            state.passcodeConfirmBuf[0] = '\0';
            state.toast = "Passcode set (mock — stored in memory only).";
            state.screen = WalletScreen::Panel;
        } else {
            state.passcodeError = err;
        }
    }
    if (smallButton(ui, "Cancel")) state.screen = WalletScreen::Panel;
    cui_dialog_end(ui);
}

void drawPasscodeChange(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Change passcode", kWalletPanelWidth, open))
        return;
    if (!open) {
        state.screen = WalletScreen::KeyProtection;
        cui_dialog_end(ui);
        return;
    }
    cui_input_opts io{};
    io.label = "Current passcode";
    io.password = true;
    io.error = state.passcodeError.empty() ? nullptr
                                           : state.passcodeError.c_str();
    (void)cui_input_ex(ui, "wallet-passcode-old", state.passcodeBuf,
                       sizeof state.passcodeBuf, &io);
    cui_input_opts io2{};
    io2.label = "New passcode";
    io2.password = true;
    (void)cui_input_ex(ui, "wallet-passcode-new2", state.passcodeConfirmBuf,
                       sizeof state.passcodeConfirmBuf, &io2);
    (void)mock;
    if (actionRow(ui, "Change passcode", true)) {
        // Mock check: the "current" passcode is any 4+ characters;
        // the new one must differ and confirm. Live change needs the
        // key store and is unavailable.
        if (std::strlen(state.passcodeBuf) < 4) {
            state.passcodeError = "Current passcode is wrong.";
        } else if (std::strcmp(state.passcodeBuf,
                               state.passcodeConfirmBuf) == 0) {
            state.passcodeError = "New passcode must differ from the old one.";
        } else {
            state.passcodeError.clear();
            state.passcodeBuf[0] = '\0';
            state.passcodeConfirmBuf[0] = '\0';
            state.toast = "Passcode changed (mock).";
            state.screen = WalletScreen::KeyProtection;
        }
    }
    if (smallButton(ui, "Cancel")) state.screen = WalletScreen::KeyProtection;
    cui_dialog_end(ui);
}

void drawKeyProtection(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Key protection", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    const char *modeName = state.vaultKind == VaultKind::Hardware
                               ? "Hardware (Touch ID / Windows Hello)"
                               : state.vaultKind == VaultKind::Open
                                     ? "None (no protection)"
                                     : "Passcode";
    labelRow(ui, "Protection", modeName);
    if (actionRow(ui, "Change passcode", false))
        state.screen = WalletScreen::PasscodeChange;
    if (actionRow(ui, "Enrol hardware protection", false,
                  !state.hardwareAvailable)) {
        state.vaultKind = VaultKind::Hardware;
    }
    if (!state.hardwareAvailable)
        note(ui, "Hardware protection is unavailable on this Linux "
                 "build — no OS provider (Touch ID / Windows Hello) "
                 "exists here.");
    if (actionRow(ui, "Remove protection", false)) {
        state.vaultKind = VaultKind::Open;
        state.toast = "Protection removed (mock).";
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- currency L12
void drawCurrency(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Choose currency", kWalletPanelWidth, open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    cui_input_opts io{};
    io.placeholder = "Search currencies…";
    io.autofocus = true;
    (void)cui_search_ex(ui, "wallet-currency-search", state.currencySearch,
                        sizeof state.currencySearch, &io);
    std::vector<FiatCurrency> list = filterCurrencies(state.currencySearch);
    // Keyboard navigation (L12): up/down, page up/down, Enter to choose.
    if (cui_key_pressed(ui, CUI_KEY_DOWN) && state.currencySelected <
                                                 (int)list.size() - 1)
        state.currencySelected++;
    if (cui_key_pressed(ui, CUI_KEY_UP) && state.currencySelected > 0)
        state.currencySelected--;
    if (cui_key_pressed(ui, CUI_KEY_PAGE_DOWN))
        state.currencySelected =
            std::min(state.currencySelected + 10, (int)list.size() - 1);
    if (cui_key_pressed(ui, CUI_KEY_PAGE_UP))
        state.currencySelected =
            std::max(state.currencySelected - 10, 0);
    if (list.empty()) {
        note(ui, "No currency matches.");
    } else {
        if (state.currencySelected >= (int)list.size())
            state.currencySelected = (int)list.size() - 1;
        if (state.currencySelected < 0) state.currencySelected = 0;
        if (cui_key_pressed(ui, CUI_KEY_ENTER)) {
            state.currency = list[state.currencySelected].code;
            state.toast = "Currency set to " + state.currency +
                          " (session preference).";
            state.screen = WalletScreen::Panel;
            cui_dialog_end(ui);
            return;
        }
        for (size_t i = 0; i < list.size(); i++) {
            std::string label = list[i].code;
            label += " — ";
            label += list[i].name;
            if (list[i].code == state.currency) label += " (current)";
            if ((int)i == state.currencySelected) label = "> " + label;
            if (actionRow(ui, label.c_str(), false)) {
                state.currency = list[i].code;
                state.toast = "Currency set to " + state.currency +
                              " (session preference).";
                state.screen = WalletScreen::Panel;
                break;
            }
        }
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- TON Connect L14
void drawTonConnect(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Connect app", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    cui_avatar_opts ao{};
    ao.size = 48;
    cui_avatar_ex(ui, state.connectAppName.c_str(), &ao);
    cui_heading(ui, state.connectAppName.c_str(), 2);
    noteStr(ui, state.connectDomain);
    cui_heading(ui, "This app will be able to:", 4);
    for (const auto &p : state.connectPermissions) noteStr(ui, "- " + p);
    note(ui, "The connection is tied to this domain — a different "
             "domain cannot reuse it.");
    if (!state.requestMessage.empty()) noteStr(ui, state.requestMessage);
    (void)mock;
    if (actionRow(ui, "Connect", true)) {
        // Connecting derives a per-dApp key: needs the engine.
        state.requestMessage =
            "Connecting needs the signing engine (per-dApp key "
            "derivation) — unavailable in this build. Nothing was "
            "connected.";
        state.toast = state.requestMessage;
    }
    if (smallButton(ui, "Cancel")) state.screen = WalletScreen::Panel;
    cui_dialog_end(ui);
}

void drawTonConnectApps(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Connected apps", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    if (state.connectedApps.empty()) {
        note(ui, "No apps connected.");
    }
    for (size_t i = 0; i < state.connectedApps.size(); i++) {
        const auto &a = state.connectedApps[i];
        labelRow(ui, a.name.c_str(), a.domain + " — since " + a.since);
        if (state.disconnectIndex == (int)i) {
            note(ui, "Disconnect this app?");
            if (actionRow(ui, "Yes, disconnect", false)) {
                state.connectedApps.erase(state.connectedApps.begin() +
                                          (int)i);
                state.disconnectIndex = -1;
                state.toast = "App disconnected.";
            }
            if (smallButton(ui, "Keep it")) state.disconnectIndex = -1;
        } else {
            if (smallButton(ui, "Disconnect"))
                state.disconnectIndex = (int)i;
        }
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Back to wallet")) state.screen = WalletScreen::Panel;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
}

void drawTonConnectRequest(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "App request", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    showToast(ui, state);
    noteStr(ui, std::string("Phase: ") +
                    tonConnectPhaseName(state.requestPhase));
    if (mock) {
        // Phase preview switcher (mock only) so each phase can be
        // screenshotted without a live dApp request.
        const char *phases[] = {"Loading", "Locked", "Restore",
                                "Confirm", "Notice", "Unhandled"};
        int phaseIdx = (int)state.requestPhase;
        if (cui_tabs_ex(ui, "wallet-tc-phases", phases, 6, &phaseIdx,
                        nullptr))
            state.requestPhase = (TonConnectPhase)phaseIdx;
    }
    switch (state.requestPhase) {
        case TonConnectPhase::Loading:
            cui_spinner_ex(ui, 32, nullptr);
            note(ui, "Loading request…");
            break;
        case TonConnectPhase::Locked:
            note(ui, "The vault is locked — unlock it to review this "
                     "request.");
            if (actionRow(ui, "Unlock vault", true)) {
                state.unlockReturnToSend = false;
                state.screen = WalletScreen::Unlock;
            }
            break;
        case TonConnectPhase::Restore:
            note(ui, "This request arrived while the key was "
                     "unavailable — restore the wallet to continue.");
            if (actionRow(ui, "Restore wallet", true))
                state.screen = WalletScreen::Import;
            break;
        case TonConnectPhase::Confirm: {
            labelRow(ui, "Transfer",
                     tonDecimal(state.requestAmountNano) + " TON");
            labelRow(ui, "Fee",
                     state.requestFeeNano < 0
                         ? "Fee quote unavailable — no signing engine"
                         : wallet::formatTon(state.requestFeeNano) +
                               " (estimated, mock)");
            labelRow(ui, "Emulation",
                     state.requestEmulationOk
                         ? "OK (mock emulation)"
                         : "Emulation unavailable in this build");
            if (state.requestBlindSigning)
                note(ui, "Blind signing: the transaction contents "
                         "cannot be shown — review carefully.");
            int view = state.requestSignBinary ? 1 : 0;
            const char *views[] = {"Sign data (text)", "Sign data (binary)"};
            (void)cui_tabs_ex(ui, "wallet-tc-signview", views, 2, &view,
                              nullptr);
            state.requestSignBinary = view == 1;
            if (state.requestSignBinary) {
                note(ui, "Raw binary view (hex of the request text):");
                cui_code(ui, hexDump(state.requestSignData).c_str());
            } else {
                noteStr(ui, state.requestSignData);
            }
            if (!state.requestMessage.empty())
                noteStr(ui, state.requestMessage);
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.gap = 8;
            cui_row_begin(ui, &row);
            if (smallButton(ui, "Confirm")) {
                wallet::StubSigner signer;
                SendOutcome o = submitTonConnectRequest(state, signer);
                if (o == SendOutcome::Pending)
                    state.requestPhase = TonConnectPhase::Notice;
            }
            if (smallButton(ui, "Decline")) {
                state.requestMessage = "Request declined.";
                state.requestPhase = TonConnectPhase::Notice;
            }
            cui_box_end(ui);
            break;
        }
        case TonConnectPhase::Notice:
            noteStr(ui, state.requestMessage.empty()
                           ? "Request handled."
                           : state.requestMessage);
            if (actionRow(ui, "OK", true)) state.screen = WalletScreen::Panel;
            break;
        case TonConnectPhase::Unhandled:
            note(ui, "This request type is not supported in this build.");
            if (actionRow(ui, "Close", true))
                state.screen = WalletScreen::Panel;
            break;
    }
    (void)mock;
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- misc L13/L15
void drawHowItWorks(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "How the wallet works", kWalletPanelWidth, open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    cui_heading(ui, "Instant transfers", 3);
    note(ui, "Send TON to any Telegram user or address, instantly.");
    cui_heading(ui, "Fees", 3);
    note(ui, "Transfers carry a network fee. Gasless transfers are not "
             "available in this build.");
    cui_heading(ui, "On-chain", 3);
    note(ui, "Your balance and history live on the TON blockchain.");
    (void)mock;
    if (actionRow(ui, "Got it", true)) state.screen = WalletScreen::Panel;
    cui_dialog_end(ui);
}

void drawFirstGrams(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Your first TON", kWalletPanelWidth, open)) return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    if (state.data.fiatRate > 0)
        noteStr(ui, "1 TON ≈ " + wallet::formatFiat(1000000000LL,
                                                    state.data.fiatRate,
                                                    state.currency));
    else
        note(ui, "1 TON — fiat rate unavailable.");
    cui_heading(ui, "Send", 3);
    note(ui, "Send TON to friends and services.");
    cui_heading(ui, "Trade", 3);
    note(ui, "Swap TON for other assets in connected apps.");
    cui_heading(ui, "Store", 3);
    note(ui, "Your TON stays in your self-custodial wallet.");
    (void)mock;
    if (actionRow(ui, "Close", true)) state.screen = WalletScreen::Panel;
    cui_dialog_end(ui);
}

void drawBusy(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Please wait", kWalletPanelWidth, open)) return;
    if (!open) {
        state.busyDismissed = true;
        state.screen = WalletScreen::Panel;
        cui_dialog_end(ui);
        return;
    }
    cui_spinner_ex(ui, 32, nullptr);
    note(ui, "Working…");
    (void)mock;
    if (actionRow(ui, "Cancel", false)) {
        state.busyDismissed = true;
        state.toast = "Cancelled.";
        state.screen = WalletScreen::Panel;
    }
    cui_dialog_end(ui);
}

void drawKeyChanged(cui_ctx *ui, WalletUiState &state, bool mock) {
    bool open = true;
    if (!beginDialog(ui, "Recipient key changed", kWalletPanelWidth, open))
        return;
    if (!open) {
        closeScreen(state);
        cui_dialog_end(ui);
        return;
    }
    note(ui, "The recipient's key changed since this send was prepared. "
             "Start over to re-check the recipient.");
    (void)mock;
    if (actionRow(ui, "Start over", true))
        state.screen = WalletScreen::SendRecipient;
    if (smallButton(ui, "Dismiss")) state.screen = WalletScreen::Panel;
    cui_dialog_end(ui);
}

}  // namespace

// ---------------------------------------------------------------- dispatcher
bool drawWalletDialogs(cui_ctx *ui, WalletUiState &state, bool mock) {
    if (s_openRequested) {
        s_openRequested = false;
        openWalletPanel(state, mock);
    }
    if (!state.panelOpen || state.screen == WalletScreen::None)
        return false;
    switch (state.screen) {
        case WalletScreen::None: return false;
        case WalletScreen::Panel: drawWalletPanel(ui, state, mock); break;
        case WalletScreen::Receive: drawWalletReceive(ui, state, mock); break;
        case WalletScreen::SendRecipient:
            drawSendRecipient(ui, state, mock);
            break;
        case WalletScreen::Send: drawSendBox(ui, state, mock); break;
        case WalletScreen::SendConfirm:
            drawSendConfirm(ui, state, mock);
            break;
        case WalletScreen::SendComment:
            drawSendComment(ui, state, mock);
            break;
        case WalletScreen::TxDetails:
            drawTxDetails(ui, state, mock);
            break;
        case WalletScreen::CollectiblePreview:
            drawCollectiblePreview(ui, state, mock);
            break;
        case WalletScreen::CollectibleTransfer:
            drawCollectibleTransfer(ui, state, mock);
            break;
        case WalletScreen::StakingIntro:
            drawStakingIntro(ui, state, mock);
            break;
        case WalletScreen::StakingAmount:
            drawStakingAmount(ui, state, mock);
            break;
        case WalletScreen::YourStake:
            drawYourStake(ui, state, mock);
            break;
        case WalletScreen::StakingPending:
            drawStakingPending(ui, state, mock);
            break;
        case WalletScreen::PhraseWarning:
            drawPhraseWarning(ui, state, mock);
            break;
        case WalletScreen::PhraseReveal:
            drawPhraseReveal(ui, state, mock);
            break;
        case WalletScreen::BackupHub:
            drawBackupHub(ui, state, mock);
            break;
        case WalletScreen::BackupPhrase:
            drawBackupPhrase(ui, state, mock);
            break;
        case WalletScreen::BackupQuiz:
            drawBackupQuiz(ui, state, mock);
            break;
        case WalletScreen::BackupDisable:
            drawBackupDisable(ui, state, mock);
            break;
        case WalletScreen::Import: drawImport(ui, state, mock); break;
        case WalletScreen::Replace: drawReplace(ui, state, mock); break;
        case WalletScreen::Conflict: drawConflict(ui, state, mock); break;
        case WalletScreen::Unlock: drawUnlock(ui, state, mock); break;
        case WalletScreen::PasscodeCreate:
            drawPasscodeCreate(ui, state, mock);
            break;
        case WalletScreen::PasscodeChange:
            drawPasscodeChange(ui, state, mock);
            break;
        case WalletScreen::KeyProtection:
            drawKeyProtection(ui, state, mock);
            break;
        case WalletScreen::Currency: drawCurrency(ui, state, mock); break;
        case WalletScreen::TonConnect:
            drawTonConnect(ui, state, mock);
            break;
        case WalletScreen::TonConnectApps:
            drawTonConnectApps(ui, state, mock);
            break;
        case WalletScreen::TonConnectRequest:
            drawTonConnectRequest(ui, state, mock);
            break;
        case WalletScreen::HowItWorks:
            drawHowItWorks(ui, state, mock);
            break;
        case WalletScreen::FirstGrams:
            drawFirstGrams(ui, state, mock);
            break;
        case WalletScreen::Busy: drawBusy(ui, state, mock); break;
        case WalletScreen::KeyChanged:
            drawKeyChanged(ui, state, mock);
            break;
    }
    return state.panelOpen && state.screen != WalletScreen::None;
}

}  // namespace telim::walletui
