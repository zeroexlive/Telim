// Telim — wallet/ TON wallet UI (CUI).
//
// Behaviour reference: tdesktop `wallet/` as documented in
// ~/workspace/analysis/tdesktop-review/wallet.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §2 layouts
// L1–L15 and §3 controls 1–62 are the spec; §4 is the state model;
// §5 is the Telim mapping (no TDLib wallet exists — custom track).
//
// Data layer: this UI codes against `src/wallet/wallet.h`
// (namespace telim::wallet) only — WalletState, TxItem, Collectible,
// formatTon/formatFiat/isValidTonAddress, ISigner/StubSigner,
// mockWalletState. It owns no keys, never generates or stores a real
// seed phrase, and never presents a transaction as sent: every signing
// attempt goes through ISigner, and the StubSigner refuses with
// RefusedNoEngine, which the UI shows honestly. A send whose outcome
// is unknown is shown as pending, never sent or failed (wallet.md
// §4 / SendError::SubmissionUnknown).
//
// Mock mode: draw/open functions take `mock`; when true, state is
// seeded from wallet::mockWalletState() and every value on screen is
// labelled mock. No live requests are made in this build — the
// toncenter/engine transport does not exist yet (wallet.md §5).
//
// Screens are drawn as CUI dialogs from drawWalletDialogs(), the
// per-frame entry the coordinator calls (same pattern as
// payments::drawPaymentsDialog). Entry points below open one screen;
// TELIM_DEBUG_WALLET values are handled by openWalletDebug() — the
// coordinator wires getenv("TELIM_DEBUG_WALLET") to it in main.cpp.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "ui/kit.h"
#include "wallet/wallet.h"

namespace telim::walletui {

// ---------------------------------------------------------------- constants
// Minimum transfer, wallet.md §4 (kTransferMinNanosDefault).
inline constexpr int64_t kWalletMinTransferNano = 100'000'000;  // 0.1 TON
// Panel proportions, wallet.md L1/L3 (392 px wide; card 190 px high).
inline constexpr float kWalletPanelWidth = 392;
inline constexpr float kWalletWideWidth = 520;
// Comment length cap. UNVERIFIED: the note cites ApplyCommentLimit
// (wallet_content.cpp:5310) without a number; 1024 is Telim's cap
// until the value is verified against the reference.
inline constexpr size_t kWalletCommentMaxChars = 1024;
// Fixed TON attached to a collectible transfer, wallet.md L8
// (CollectibleTransferAttachedNanos, wallet_session.h:451 region).
// UNVERIFIED: the note gives no value; 0.05 TON is Telim's placeholder
// until the value is verified.
inline constexpr int64_t kCollectibleTransferAttachedNano = 50'000'000;
// Gas reserve kept back by "Stake all", wallet.md L9 (gas minimums).
// UNVERIFIED: the note gives no value; 0.05 TON is Telim's placeholder.
inline constexpr int64_t kStakingGasReserveNano = 50'000'000;
// Minimum stake. UNVERIFIED: the note names a too-small-stake error
// (lng_wallet_staking_error_*) without a value; 1 TON is Telim's
// placeholder until verified.
inline constexpr int64_t kStakingMinNano = 1'000'000'000;
// Mock staking APR (percent). Labelled mock wherever shown; the real
// APR is server-served (wallet.md §6 item 10, UNVERIFIED source).
inline constexpr double kMockStakingAprPercent = 5.0;

// ---------------------------------------------------------------- pure helpers
// Parses a TON amount typed by the user ("1.5", "0.1"). A comma is
// refused (wallet.md L4: OpenSendGramsLink refuses commas). Returns
// false + `error` when malformed; `nano` is untouched then.
bool parseTonAmount(const std::string &text, int64_t &nano,
                    std::string &error);
// "1.5" TON -> nano, for fiat-typed entry at the given rate (TON per
// 1 unit of fiat is 1/rate). False when malformed or rate unavailable.
bool parseFiatAmount(const std::string &text, double fiatRate,
                     int64_t &nano, std::string &error);
// Address printed in groups of 4 characters (wallet.md L6).
std::string groupAddress4(const std::string &address);
// Short address for list rows: first 6 + "..." + last 4.
std::string shortAddress(const std::string &address);
// "" when the send amount is usable, else the error text (minimum,
// insufficient balance incl. fee). feeNano < 0 means the fee quote is
// unavailable — the balance check then ignores the fee and the caller
// must show the fee as unavailable.
std::string sendAmountError(int64_t amountNano, int64_t balanceNano,
                            int64_t feeNano);
// Fee estimate used ONLY in mock mode, labelled "estimated (mock)" on
// screen. There is no fee engine in this build, so live mode has no
// fee quote at all (feeNano = -1, "unavailable").
int64_t estimateFeeNano(int64_t amountNano);
// Yearly staking return in nano at aprPercent.
int64_t stakingYearlyNano(int64_t stakedNano, double aprPercent);
// "" when the passcode is acceptable, else the error text.
std::string validatePasscode(const std::string &pass,
                             const std::string &confirm);
// "" when the 24 imported words are well-formed (count + letters
// only), else the error text. Wordlist membership cannot be checked
// in this build (no wordlist in the tree) — that is stated on screen,
// not faked.
std::string validateImportWords(const std::vector<std::string> &words);
// Splits pasted phrase text on whitespace.
std::vector<std::string> splitPhraseWords(const std::string &text);
// True when the comment exceeds the length cap.
bool commentTooLong(const std::string &comment);

// Fiat currencies for the chooser (wallet.md L12). Names are the
// standard ISO 4217 English names.
struct FiatCurrency {
    const char *code;
    const char *name;
};
const std::vector<FiatCurrency> &fiatCurrencies();
// Substring filter (ASCII case-folded) over code + name.
std::vector<FiatCurrency> filterCurrencies(const std::string &query);

// ---------------------------------------------------------------- send outcome
// Three outcomes, never two (wallet.md §7 item 8): a refused send is
// NotSent, an unknown outcome is Pending.
enum class SendOutcome { None, NotSent, Pending, SubmittedMock };
enum class SignOutcome { RefusedNoEngine, Locked, Invalid, Unknown };

// Maps an ISigner result to the UI outcome + honest message text.
// RefusedNoEngine -> "signing engine not available — nothing was sent".
SignOutcome mapSignResult(wallet::SignResult r, std::string &message);

// ---------------------------------------------------------------- TON Connect
enum class TonConnectPhase {
    Loading,
    Locked,
    Restore,
    Confirm,
    Notice,
    Unhandled,
};
const char *tonConnectPhaseName(TonConnectPhase phase);

// ---------------------------------------------------------------- screens
// One value per wallet.md layout L1–L15 (plus Busy/KeyChanged from §3).
enum class WalletScreen {
    None,
    Panel,               // L1/L2 wallet home
    Receive,             // L6
    SendRecipient,       // L5 recipient picker
    Send,                // L5 send box
    SendConfirm,         // L5 confirm box
    SendComment,         // L5 comment box
    TxDetails,           // L7
    CollectiblePreview,  // L8
    CollectibleTransfer, // L8
    StakingIntro,        // L9
    StakingAmount,       // L9
    YourStake,           // L9
    StakingPending,      // L9
    PhraseWarning,       // L10
    PhraseReveal,        // L10
    BackupHub,           // L10
    BackupPhrase,        // L10
    BackupQuiz,          // L10
    BackupDisable,       // L10
    Import,              // L10
    Replace,             // L10
    Conflict,            // L10
    Unlock,              // L11
    PasscodeCreate,      // L11
    PasscodeChange,      // L11
    KeyProtection,       // L11
    Currency,            // L12
    TonConnect,          // L14 connect box
    TonConnectApps,      // L14 connected apps
    TonConnectRequest,   // L14 request box
    HowItWorks,          // L13
    FirstGrams,          // L13
    Busy,                // L15
    KeyChanged,          // L15
};

enum class TonNameState { Idle, Resolving, Resolved, NotFound, Error };
enum class VaultKind { Unknown, Passcode, Open, Hardware };
enum class GiftMoveState { None, Shortfall, Refused, Blocked };

struct RecentRecipient {
    std::string name;
    std::string address;
    std::string tonName;  // "" when none
};

struct ConnectedApp {
    std::string name;
    std::string domain;
    std::string since;
};

struct WalletUiState {
    bool panelOpen = false;
    WalletScreen screen = WalletScreen::None;
    // Live snapshot from the data layer (mock-seeded when mock).
    wallet::WalletState data;
    bool hasData = false;  // false until seeded / loaded
    // Session preference (wallet.md L12: choice persists as a session
    // preference). In-memory for this build; the settings-store write
    // is coordinator follow-up — see the report.
    std::string currency = "USD";
    std::string toast;
    // Panel.
    int panelTab = 0;  // 0 Transactions, 1 Collectibles
    bool panelMenuOpen = false;
    bool protectRowDismissed = false;
    int selectedTx = -1;
    bool txOpenedFromOutside = false;
    int selectedCollectible = -1;
    bool showInGifts = false;
    GiftMoveState giftMoveState = GiftMoveState::None;
    // Send flow.
    char recipientSearch[128] = "";
    TonNameState tonNameState = TonNameState::Idle;
    std::string recipientName;
    std::string recipientAddress;
    std::string recipientTonName;
    char amountTonBuf[64] = "";
    char amountFiatBuf[64] = "";
    bool amountInFiat = false;
    int64_t amountNano = 0;
    int64_t feeNano = -1;  // -1 = fee quote unavailable
    std::string amountError;
    char commentBuf[kWalletCommentMaxChars + 1] = "";
    bool commentEncrypted = false;
    bool feeChanged = false;  // re-confirmation required (L5)
    int64_t confirmedFeeNano = -1;
    SendOutcome sendOutcome = SendOutcome::None;
    std::string sendMessage;  // honest outcome text (refusal, pending)
    std::vector<RecentRecipient> recentRecipients;
    // Collectible transfer.
    char collectibleRecipient[128] = "";
    std::string collectibleTransferError;
    // Staking.
    char stakeAmountBuf[64] = "";
    std::string stakeError;
    int64_t stakedNano = 0;  // mock staked amount
    bool stakePending = false;
    bool stakePendingStale = false;
    // Phrase / backup / import / replace / conflict.
    bool phraseWarningAccepted = false;
    std::array<char[32], 24> phraseWords{};
    int quizIndices[3] = {2, 6, 14};  // 0-based word positions asked
    char quizAnswers[3][32] = {};
    std::string quizError;
    bool backupEnabled = false;
    char importBuf[1024] = "";
    std::string importError;
    bool importWellFormed = false;
    std::vector<std::string> parkedWallets;
    int selectedParked = -1;
    // Unlock / key protection.
    VaultKind vaultKind = VaultKind::Passcode;
    bool vaultUnlocked = false;
    bool vaultLocked = false;  // locked-vault state (L11)
    bool unlockReturnToSend = false;  // unlock was entered from Send
    char passcodeBuf[64] = "";
    char passcodeConfirmBuf[64] = "";
    std::string passcodeError;
    int passcodeAttempts = 0;
    bool forgotConfirm = false;
    int keyProtectionMode = 0;  // 0 passcode, 1 hardware
    bool hardwareAvailable = false;  // no OS provider on this Linux build
    // Currency chooser.
    char currencySearch[64] = "";
    int currencySelected = 0;
    // TON Connect.
    std::string connectAppName;
    std::string connectDomain;
    std::vector<std::string> connectPermissions;
    std::vector<ConnectedApp> connectedApps;
    TonConnectPhase requestPhase = TonConnectPhase::Loading;
    int64_t requestAmountNano = 0;
    int64_t requestFeeNano = -1;
    bool requestEmulationOk = false;
    bool requestBlindSigning = false;
    bool requestSignBinary = false;  // text vs binary sign-data view
    std::string requestSignData;
    std::string requestMessage;  // outcome text (refusal, decline)
    int disconnectIndex = -1;    // app awaiting disconnect confirm
    // Receive box QR cache (caller-owned, kit::QrCache).
    kit::QrCache qrCache;
    // Busy box.
    bool busyDismissed = false;
};

// ---------------------------------------------------------------- entry points
// Seeds mock data (wallet::mockWalletState + recent recipients,
// connected apps, parked wallets, demo staking). Labelled mock.
void seedMockWallet(WalletUiState &state);
void openWalletPanel(WalletUiState &state, bool mock);
void openWalletReceive(WalletUiState &state, bool mock);
void openWalletSend(WalletUiState &state, bool mock,
                    const std::string &recipientAddress = "",
                    int64_t amountNano = 0);
void openWalletSendToUser(WalletUiState &state, bool mock,
                          const std::string &userName,
                          const std::string &address);
void openWalletTxDetails(WalletUiState &state, bool mock, int txIndex);
void openWalletCollectible(WalletUiState &state, bool mock, int index);
void openWalletStaking(WalletUiState &state, bool mock);
void openWalletKeys(WalletUiState &state, bool mock);  // backup hub (L10)
void openWalletCurrency(WalletUiState &state, bool mock);
void openWalletTonConnect(WalletUiState &state, bool mock,
                          const std::string &appName,
                          const std::string &domain);
void openWalletTonConnectApps(WalletUiState &state, bool mock);
void openWalletTonConnectRequest(WalletUiState &state, bool mock);
void openWalletUnlock(WalletUiState &state, bool mock);
void openWalletHowItWorks(WalletUiState &state, bool mock);
void openWalletFirstGrams(WalletUiState &state, bool mock);
void openWalletImport(WalletUiState &state, bool mock);
void openWalletConflict(WalletUiState &state, bool mock);
void closeWallet(WalletUiState &state);

// TELIM_DEBUG_WALLET trigger (coordinator wires
// getenv("TELIM_DEBUG_WALLET") to this in main.cpp). Values:
//   "1" | "panel"        wallet panel (mock-seeded)
//   "receive"            receive box
//   "send"               send recipient picker
//   "send-confirm"       send box prefilled with a mock send
//   "tx"                 transaction details (first history row)
//   "collectibles"       panel on the Collectibles tab
//   "collectible"        collectible preview (first item)
//   "staking"            staking intro
//   "phrase"             phrase warning box
//   "backup"             backup hub
//   "import"             import box
//   "replace"            replace box
//   "conflict"           conflict box
//   "unlock"             vault unlock box
//   "passcode"           passcode create box
//   "protection"         key-protection box
//   "currency"           currency chooser
//   "connect"            TON Connect connect box (mock dApp)
//   "apps"               connected-apps box
//   "request"            TON Connect request box (Confirm phase)
//   "how"                How-it-works box
//   "firstgrams"         first-grams box
//   "busy"               busy box
// Unknown values open the panel.
void openWalletDebug(WalletUiState &state, const char *value);

// Settings TON screen bridge: settings.cpp calls this when the user
// taps "Open wallet"; drawWalletDialogs() consumes the request and
// opens the panel. Lets settings.cpp stay decoupled from the wallet
// state object (it cannot own one — see settings.cpp).
void requestOpenWalletPanel();

// Per-frame draw. No-op while the wallet is closed. Returns true while
// any wallet screen is open. `mock` = mock data (no live requests).
// Consumes a pending requestOpenWalletPanel() request.
bool drawWalletDialogs(cui_ctx *ui, WalletUiState &state, bool mock);

// Runs one send attempt through `signer` (the UI passes a StubSigner,
// whose sign() always returns RefusedNoEngine). Sets
// state.sendOutcome / state.sendMessage. Never marks a refused or
// unknown send as sent.
SendOutcome submitSend(WalletUiState &state, wallet::ISigner &signer);
// Same refusal path for a TON Connect request confirmation.
SendOutcome submitTonConnectRequest(WalletUiState &state,
                                    wallet::ISigner &signer);

}  // namespace telim::walletui
