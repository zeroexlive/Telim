// Telim wallet signing tests: TonWallet manager requests, send-request
// builders, the UI send flow with a fake signer (no real signer, no
// network, no funds), the confirm gate, and TDLib update/response
// routing for the wallet state and the send journal.
//
// The merged send path is also exercised end-to-end offline with the
// published ton-crypto test vectors (mnemonic -> keys -> signed BOC):
// the real BOC builder + real Ed25519 signer sign a transfer and the
// embedded signature is verified against the vector public key.
// Nothing is ever broadcast; the TdClient used here is the stub (no
// TDLib linked in the test), so manager calls return @extra ids and
// send nothing.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <openssl/evp.h>

#include "api/managers.h"
#include "json.h"
#include "tdlib_client.h"
#include "ui/wallet.h"
#include "wallet/boc.h"
#include "wallet/boc_build.h"
#include "wallet/mnemonic.h"
#include "wallet/mnemonic_wordlist.h"
#include "wallet/signer.h"
#include "wallet/wallet_signer.h"

static int failures = 0;
static int checks = 0;
static int sectionStartFailures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

static void beginSection(const char *name) {
    sectionStartFailures = failures;
    std::printf("--- %s\n", name);
}

static void endSection(const char *name) {
    if (failures == sectionStartFailures) {
        std::printf("PASS %s\n", name);
    } else {
        std::printf("FAIL %s\n", name);
    }
}

namespace {

using telim::Json;
using telim::api::TonWalletManager;
using telim::wallet::GaslessTerms;
using telim::wallet::ISigner;
using telim::wallet::SignResult;
using telim::wallet::StubSigner;
using telim::walletui::GiftMoveState;
using telim::walletui::PendingSend;
using telim::walletui::SendOutcome;
using telim::walletui::SignedTransfer;
using telim::walletui::WalletUiState;
using telim::walletui::applyImportWords;
using telim::walletui::applyTonWalletResponse;
using telim::walletui::applyTonWalletUpdate;
using telim::walletui::buildWalletInfoQuery;
using telim::walletui::loadStateSigner;
using telim::walletui::parseWalletSeqnoResponse;
using telim::walletui::requestWalletSeqno;
using telim::walletui::submitCollectibleMove;
using telim::walletui::submitSend;
using telim::walletui::submitSignedTransfer;

bool parseFrame(const std::string &text, Json &out) {
    return telim::jsonParse(text, out);
}

// Hex decoding for the published test-vector public key.
bool hexToBytes(const std::string &hex, std::vector<uint8_t> &out) {
    if (hex.size() % 2 != 0) return false;
    out.clear();
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = nibble(hex[i]);
        int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

// Ed25519 verify (OpenSSL EVP) for the end-to-end signer test.
bool ed25519Verify(const std::vector<uint8_t> &pubkey32,
                   const std::vector<uint8_t> &message,
                   const std::vector<uint8_t> &signature64) {
    if (pubkey32.size() != 32 || signature64.size() != 64) return false;
    EVP_PKEY *key = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519, nullptr, pubkey32.data(), pubkey32.size());
    if (!key) return false;
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    bool ok = false;
    if (ctx &&
        EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1) {
        ok = EVP_DigestVerify(ctx, signature64.data(),
                              signature64.size(), message.data(),
                              message.size()) == 1;
    }
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    return ok;
}

// Fake signer: records calls, signs with a canned prefix. Never a
// real engine — the point is to exercise the UI flow without Worker
// B's real signer.
struct FakeSigner : ISigner {
    int calls = 0;
    SignResult result = SignResult::Ok;
    SignResult sign(const std::string &bocBase64,
                    std::string &outSigned) override {
        calls++;
        outSigned = "SIGNED:" + bocBase64;
        return result;
    }
};

const char *kAliceAddress =
    "EQAvKxAMPLEAlice00000000000000000000000000000000";
const char *kSenderAddress =
    "EQAvKxAMPLESender0000000000000000000000000000000";

// A valid recipient: the tonutils-rs v4r2-default fixture address
// (bounceable form, CRC-checked — Worker B's anchor). The mock
// "AMPLE" strings above are not valid TON addresses and the real
// transfer builder rejects them, so send-path tests use this one.
const char *kValidRecipient =
    "EQCQqH256ZpSbHiVgQznxnScA0fc67PntxMZjQzAtFUssg5I";
const char *kValidRecipientRaw =
    "0:90a87db9e99a526c7895810ce7c6749c0347dcebb3e7b713198d0cc0b4552cb2";
// The zero address (Worker A: the often-quoted "...ADAU" fails the
// CRC; "...AM9c" is the correct one). Used as a synthetic NFT item.
const char *kZeroAddress =
    "EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9c";

// Published ton-crypto vector 0 (mnemonic.spec.ts): hospital/stove/
// .../solution -> public key f6c450a1... (see test_signer.cpp).
// Test vectors only — never real funds.
const char *kVector0Words[24] = {
    "hospital", "stove", "relief", "fringe", "tongue", "always",
    "charge", "angry", "urge", "sentence", "again", "match", "nerve",
    "inquiry", "senior", "coconut", "label", "tumble", "carry",
    "category", "beauty", "bean", "road", "solution"};
const char *kVector0PubkeyHex =
    "f6c450a16bb1c514e22f1977e390a3025599aa1e7b00068a6aacf2119484c1bd";

std::vector<std::string> vector0Words() {
    return std::vector<std::string>(kVector0Words, kVector0Words + 24);
}

WalletUiState armedSendState() {
    WalletUiState state;
    state.data.address = kSenderAddress;
    state.data.balanceNano = 10'000'000'000LL;  // 10 TON
    state.data.presence = telim::wallet::Presence::Ready;
    state.data.mode = telim::wallet::DeviceMode::Full;
    state.hasData = true;
    state.recipientAddress = kValidRecipient;
    state.recipientName = "Alice";
    state.amountNano = 1'500'000'000LL;  // 1.5 TON
    std::snprintf(state.amountTonBuf, sizeof state.amountTonBuf, "1.5");
    state.feeNano = 1'000'000LL;
    state.confirmedFeeNano = state.feeNano;  // fee confirmed
    state.feeChanged = false;
    state.vaultUnlocked = true;
    state.commentBuf[0] = '\0';
    // The send builder needs a freshly fetched sequence number; the
    // armed state stands in for a wallet whose seqno was fetched.
    state.walletSeqnoKnown = true;
    state.walletSeqno = 7;
    return state;
}

// ------------------------------------------------------------ manager
void testTonWalletManager() {
    beginSection("tonwallet: manager requests");
    telim::TdClient td;  // stub (no TDLib linked in the test)
    TonWalletManager m(td);
    // Every method returns a nonzero, distinct @extra id (the stub
    // TdClient stamps @extra and sends nothing).
    int64_t e1 = m.loadTonWalletState();
    int64_t e2 = m.loadTonWalletGaslessTransfersInfo();
    int64_t e3 = m.getTonWalletTransactions("", "", 50);
    int64_t e4 = m.getTonWalletTransactions("incoming", "", 50);
    int64_t e5 = m.getTonWalletTransactions("outgoing", "off", 20);
    int64_t e6 = m.getTonWalletTransaction("tx-1");
    int64_t e7 = m.getTonWalletTransactionByMsgHash("TU9DS0hBU0g=");
    int64_t e8 = m.createUserTonWallet(123);
    int64_t e9 = m.getAddressTonWallet(kAliceAddress);
    int64_t e10 = m.getTonWalletSecretPhrase("pw");
    int64_t e11 = m.deleteTonWallet("");
    int64_t e12 = m.sendTonWalletTransaction("UkVH", "");
    int64_t e13 = m.sendTonWalletTransfer(0, kAliceAddress, 1500000000LL,
                                         "hi", false, 7, "UkVH", "");
    int64_t e14 = m.sendTonCenterApiRequest("/getAddressBalance", false,
                                           "address=EQAv");
    int64_t e15 = m.sendTonCenterApiRequest("/sendBoc", true, "eyJ9");
    int64_t e16 = m.getTonCenterStreamingApiUrl();
    int64_t e17 = m.getTonWalletNfts("", 20);
    int64_t ids[] = {e1, e2, e3, e4, e5, e6, e7, e8, e9, e10,
                     e11, e12, e13, e14, e15, e16, e17};
    for (int64_t id : ids) CHECK(id != 0);
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++)
        for (size_t j = i + 1; j < sizeof ids / sizeof ids[0]; j++)
            CHECK(ids[i] != ids[j]);
    endSection("tonwallet: manager requests");
}

void testSendBuilders() {
    beginSection("tonwallet: send builders");
    Json tx = telim::api::buildSendTonWalletTransactionRequest("UkVH",
                                                              "R0FT");
    CHECK(tx.tdType() == "sendTonWalletTransaction");
    CHECK(tx.find("regular_transaction_data")->asString() == "UkVH");
    CHECK(tx.find("gasless_transaction_data")->asString() == "R0FT");
    // Empty gasless data forces a regular transaction (td_api.tl).
    Json tx2 = telim::api::buildSendTonWalletTransactionRequest("UkVH", "");
    CHECK(tx2.find("gasless_transaction_data")->asString().empty());

    Json tr = telim::api::buildSendTonWalletTransferRequest(
        0, kAliceAddress, 1500000000LL, "hi", false, 7, "UkVH", "");
    CHECK(tr.tdType() == "sendTonWalletTransfer");
    CHECK(tr.find("user_id")->asInt() == 0);
    CHECK(tr.find("address")->asString() == kAliceAddress);
    CHECK(tr.find("amount")->asInt() == 1500000000LL);
    CHECK(tr.find("comment")->asString() == "hi");
    CHECK(tr.find("is_comment_encrypted")->asBool(false) == false);
    CHECK(tr.find("sending_id")->asInt() == 7);
    CHECK(tr.find("regular_transfer_data")->asString() == "UkVH");
    CHECK(tr.find("gasless_transfer_data")->asString().empty());
    // Bytes fields carry the base64 strings verbatim: the JSON value
    // IS the base64 encoding TDLib expects for `bytes`.
    Json tr2 = telim::api::buildSendTonWalletTransferRequest(
        42, kAliceAddress, 100000000LL, "", true, 1, "QUJD", "REVG");
    CHECK(tr2.find("user_id")->asInt() == 42);
    CHECK(tr2.find("regular_transfer_data")->asString() == "QUJD");
    CHECK(tr2.find("gasless_transfer_data")->asString() == "REVG");
    endSection("tonwallet: send builders");
}

// ------------------------------------------------------------ send flow
void testSubmitSignedTransfer() {
    beginSection("tonwallet: submit signed transfer (fake signer)");
    WalletUiState state = armedSendState();
    FakeSigner fake;
    SignedTransfer got;
    int hookCalls = 0;
    state.submitTransfer = [&](const SignedTransfer &t) {
        hookCalls++;
        got = t;
        return (int64_t)4242;
    };
    SendOutcome o = submitSignedTransfer(state, fake, "UkVH", "R0FT");
    CHECK(o == SendOutcome::Pending);
    CHECK(fake.calls == 2);  // regular + gasless BOCs both signed
    CHECK(hookCalls == 1);
    CHECK(got.regularSignedBase64 == "SIGNED:UkVH");
    CHECK(got.gaslessSignedBase64 == "SIGNED:R0FT");
    CHECK(got.address == kValidRecipient);
    CHECK(got.amountNano == 1500000000LL);
    CHECK(got.sendingId == 1);
    CHECK(state.sendExtra == 4242);
    CHECK(state.sendOutcome == SendOutcome::Pending);
    CHECK(state.pendingSends.size() == 1);
    CHECK(state.pendingSends[0].operationId == "op-1");
    CHECK(state.pendingSends[0].recipientAddress == kValidRecipient);
    CHECK(state.pendingSends[0].gasless == true);
    CHECK(!state.pendingSends[0].resolved);
    // History gains a sending row (wallet.md L5).
    CHECK(!state.data.history.empty());
    CHECK(state.data.history[0].status == "Pending");
    CHECK(state.data.history[0].id == "op-1");

    // Regular-only: no gasless BOC means one signature, empty data.
    WalletUiState state2 = armedSendState();
    FakeSigner fake2;
    SignedTransfer got2;
    state2.submitTransfer = [&](const SignedTransfer &t) {
        got2 = t;
        return (int64_t)4243;
    };
    SendOutcome o2 = submitSignedTransfer(state2, fake2, "UkVH", "");
    CHECK(o2 == SendOutcome::Pending);
    CHECK(fake2.calls == 1);
    CHECK(got2.gaslessSignedBase64.empty());
    CHECK(state2.pendingSends[0].gasless == false);
    endSection("tonwallet: submit signed transfer (fake signer)");
}

void testConfirmGate() {
    beginSection("tonwallet: confirm gate");
    // Fee changed since the quote: no sign, no submit — the confirm
    // step must happen again first.
    WalletUiState state = armedSendState();
    state.feeChanged = true;
    state.confirmedFeeNano = -1;
    FakeSigner fake;
    int hookCalls = 0;
    state.submitTransfer = [&](const SignedTransfer &) {
        hookCalls++;
        return (int64_t)1;
    };
    SendOutcome o = submitSend(state, fake);
    CHECK(o == SendOutcome::NotSent);
    CHECK(fake.calls == 0);
    CHECK(hookCalls == 0);
    CHECK(state.sendMessage.find("confirm again") != std::string::npos);

    // Below the 0.1 TON minimum: same — nothing signed or submitted.
    WalletUiState small = armedSendState();
    small.amountNano = 50'000'000LL;  // 0.05 TON
    FakeSigner fake2;
    int hookCalls2 = 0;
    small.submitTransfer = [&](const SignedTransfer &) {
        hookCalls2++;
        return (int64_t)1;
    };
    SendOutcome o2 = submitSend(small, fake2);
    CHECK(o2 == SendOutcome::NotSent);
    CHECK(fake2.calls == 0);
    CHECK(hookCalls2 == 0);

    // StubSigner refusal: nothing submitted either.
    WalletUiState refused = armedSendState();
    StubSigner stub;
    int hookCalls3 = 0;
    refused.submitTransfer = [&](const SignedTransfer &) {
        hookCalls3++;
        return (int64_t)1;
    };
    SendOutcome o3 = submitSignedTransfer(refused, stub, "UkVH", "");
    CHECK(o3 == SendOutcome::NotSent);
    CHECK(hookCalls3 == 0);
    CHECK(refused.sendMessage.find("not available") != std::string::npos);

    // Signed but no live transport wired: nothing is faked as sent.
    WalletUiState noHook = armedSendState();
    FakeSigner fake4;
    SendOutcome o4 = submitSignedTransfer(noHook, fake4, "UkVH", "");
    CHECK(o4 == SendOutcome::NotSent);
    CHECK(fake4.calls == 1);  // signed, then refused at the submit step
    CHECK(noHook.sendMessage.find("No live transport") !=
          std::string::npos);
    endSection("tonwallet: confirm gate");
}

void testSubmitSendBuilderGate() {
    beginSection("tonwallet: submitSend builder step");
    // The real builder is present (merged Workers A/B): with valid
    // inputs the send proceeds past the build step to signing and
    // the fake hook, and the built BOC is a real v4R2 transfer.
    WalletUiState state = armedSendState();
    FakeSigner fake;
    SignedTransfer captured;
    state.submitTransfer = [&](const SignedTransfer &t) {
        captured = t;
        return (int64_t)4242;
    };
    SendOutcome o = submitSend(state, fake);
    CHECK(o == SendOutcome::Pending);
    CHECK(fake.calls == 1);
    CHECK(!captured.regularSignedBase64.empty());
    CHECK(captured.regularSignedBase64.rfind("SIGNED:", 0) == 0);
    // The unsigned BOC under the fake signature is a real transfer
    // BOC: it parses, and its comment-free body is well-formed.
    std::string unsignedBoc =
        captured.regularSignedBase64.substr(std::strlen("SIGNED:"));
    auto tree = telim::wallet::ParseBocTree(unsignedBoc);
    CHECK(tree.has_value());
    CHECK(!tree->cells.empty());
    endSection("tonwallet: submitSend builder step");
}

void testSeqnoParsing() {
    beginSection("tonwallet: seqno response parsing");
    int32_t seqno = -1;
    int32_t walletId = -1;
    std::string err;
    // docs.ton.org getWalletInformation example shape (v4r2).
    CHECK(parseWalletSeqnoResponse(
        R"({"ok":true,"result":{"@type":"ext.accounts.walletInformation","wallet":true,"balance":"2500000000","account_state":"active","wallet_type":"wallet v4 r2","seqno":7,"wallet_id":698983191,"is_signature_allowed":true}})",
        seqno, walletId, err));
    CHECK(seqno == 7);
    CHECK(walletId == 698983191);
    // wallet_id absent -> v4R2 default.
    CHECK(parseWalletSeqnoResponse(
        R"({"ok":true,"result":{"wallet":true,"wallet_type":"wallet v4 r2","seqno":0}})",
        seqno, walletId, err));
    CHECK(seqno == 0);
    CHECK(walletId == 698983191);
    // wallet_type absent -> assumed v4R2.
    CHECK(parseWalletSeqnoResponse(
        R"({"ok":true,"result":{"wallet":true,"seqno":3}})",
        seqno, walletId, err));
    CHECK(seqno == 3);
    // Not a wallet.
    CHECK(!parseWalletSeqnoResponse(
        R"({"ok":true,"result":{"wallet":false,"seqno":0}})",
        seqno, walletId, err));
    CHECK(!err.empty());
    // Non-v4 wallet type: the builder only speaks v4R2.
    CHECK(!parseWalletSeqnoResponse(
        R"({"ok":true,"result":{"wallet":true,"wallet_type":"wallet v5 r1","seqno":1}})",
        seqno, walletId, err));
    CHECK(err.find("v5") != std::string::npos);
    // Not ok / malformed / missing seqno / negative seqno.
    CHECK(!parseWalletSeqnoResponse(
        R"({"ok":false,"error":"bad address"})", seqno, walletId, err));
    CHECK(!parseWalletSeqnoResponse("not json", seqno, walletId, err));
    CHECK(!parseWalletSeqnoResponse(
        R"({"ok":true,"result":{"wallet":true}})", seqno, walletId,
        err));
    CHECK(!parseWalletSeqnoResponse(
        R"({"ok":true,"result":{"wallet":true,"seqno":-1}})", seqno,
        walletId, err));
    // Query builder: the friendly address is URL-safe as-is; a raw
    // address gets its colon encoded.
    CHECK(buildWalletInfoQuery(kValidRecipient) ==
          std::string("address=") + kValidRecipient);
    CHECK(buildWalletInfoQuery("0:abc") == "address=0%3Aabc");
    endSection("tonwallet: seqno response parsing");
}

void testSeqnoGating() {
    beginSection("tonwallet: seqno gating");
    // Unknown seqno: nothing is built or signed.
    {
        WalletUiState state = armedSendState();
        state.walletSeqnoKnown = false;
        state.walletSeqno = -1;
        FakeSigner fake;
        int hookCalls = 0;
        state.submitTransfer = [&](const SignedTransfer &) {
            hookCalls++;
            return (int64_t)1;
        };
        SendOutcome o = submitSend(state, fake);
        CHECK(o == SendOutcome::NotSent);
        CHECK(fake.calls == 0);
        CHECK(hookCalls == 0);
        CHECK(state.sendMessage.find("sequence number") !=
              std::string::npos);
    }
    // Still fetching: the message says to wait.
    {
        WalletUiState state = armedSendState();
        state.walletSeqnoKnown = false;
        state.walletSeqnoFetching = true;
        FakeSigner fake;
        SendOutcome o = submitSend(state, fake);
        CHECK(o == SendOutcome::NotSent);
        CHECK(fake.calls == 0);
        CHECK(state.sendMessage.find("Still fetching") !=
              std::string::npos);
    }
    // Fetch failed: the failure is named.
    {
        WalletUiState state = armedSendState();
        state.walletSeqnoKnown = false;
        state.seqnoError = "kaboom";
        FakeSigner fake;
        SendOutcome o = submitSend(state, fake);
        CHECK(o == SendOutcome::NotSent);
        CHECK(fake.calls == 0);
        CHECK(state.sendMessage.find("kaboom") != std::string::npos);
    }
    // No live transport: the fetch refuses honestly.
    {
        WalletUiState state = armedSendState();
        state.requestTonCenter = nullptr;
        CHECK(!requestWalletSeqno(state));
        CHECK(!state.seqnoError.empty());
    }
    endSection("tonwallet: seqno gating");
}

void testSeqnoInvalidationAndRouting() {
    beginSection("tonwallet: seqno invalidation + routing");
    // A successful submit invalidates the cached seqno: the
    // in-flight message may consume it, so the next send re-fetches.
    {
        WalletUiState state = armedSendState();
        FakeSigner fake;
        state.submitTransfer = [](const SignedTransfer &) {
            return (int64_t)4242;
        };
        CHECK(submitSend(state, fake) == SendOutcome::Pending);
        CHECK(!state.walletSeqnoKnown);
        CHECK(state.walletSeqno == -1);
    }
    // Request + response round-trip through a fake hook.
    {
        WalletUiState state = armedSendState();
        state.walletSeqnoKnown = false;
        state.walletSeqno = -1;
        std::string seenEndpoint;
        std::string seenQuery;
        state.requestTonCenter = [&](const std::string &endpoint,
                                     bool isPost,
                                     const std::string &query) {
            seenEndpoint = endpoint;
            seenQuery = query;
            (void)isPost;
            return (int64_t)777;
        };
        CHECK(requestWalletSeqno(state));
        CHECK(state.seqnoExtra == 777);
        CHECK(state.walletSeqnoFetching);
        CHECK(seenEndpoint == "getWalletInformation");
        CHECK(seenQuery.rfind("address=", 0) == 0);
        Json frame;
        CHECK(parseFrame(
            R"({"@type":"text","text":"{\"ok\":true,\"result\":{\"wallet\":true,\"wallet_type\":\"wallet v4 r2\",\"seqno\":9,\"wallet_id\":698983191}}","@extra":777})",
            frame));
        CHECK(applyTonWalletResponse(state, frame));
        CHECK(state.walletSeqnoKnown);
        CHECK(state.walletSeqno == 9);
        CHECK(state.chainWalletId == 698983191);
        CHECK(!state.walletSeqnoFetching);
        CHECK(state.seqnoExtra == 0);
    }
    // A toncenter error frame fails the fetch honestly.
    {
        WalletUiState state = armedSendState();
        state.walletSeqnoKnown = false;
        state.seqnoExtra = 778;
        state.walletSeqnoFetching = true;
        Json frame;
        CHECK(parseFrame(
            R"({"@type":"error","code":500,"message":"toncenter down","@extra":778})",
            frame));
        CHECK(applyTonWalletResponse(state, frame));
        CHECK(!state.walletSeqnoKnown);
        CHECK(!state.walletSeqnoFetching);
        CHECK(state.seqnoError == "toncenter down");
    }
    endSection("tonwallet: seqno invalidation + routing");
}

void testGaslessRegularOnly() {
    beginSection("tonwallet: gasless regular-only");
    // Gasless-eligible (terms + remaining free transfers) but no
    // gasless builder exists: the send goes as a regular paid
    // transfer with empty gasless data — never a refusal, never a
    // faked gasless BOC. The confirm screen says so explicitly.
    WalletUiState state = armedSendState();
    state.hasGaslessTerms = true;
    state.gaslessTerms.minimumNano = 100'000'000LL;
    state.gaslessTerms.remainingFreeTransfers = 3;
    CHECK(state.gaslessTerms.eligible(state.amountNano));
    FakeSigner fake;
    SignedTransfer captured;
    state.submitTransfer = [&](const SignedTransfer &t) {
        captured = t;
        return (int64_t)4242;
    };
    CHECK(submitSend(state, fake) == SendOutcome::Pending);
    CHECK(fake.calls == 1);  // regular only: no second signing
    CHECK(captured.gaslessSignedBase64.empty());
    CHECK(!captured.regularSignedBase64.empty());
    endSection("tonwallet: gasless regular-only");
}

void testImportWords() {
    beginSection("tonwallet: import words");
    std::string err;
    // The published vector phrase imports and lands in session
    // memory.
    {
        WalletUiState state;
        CHECK(applyImportWords(state, vector0Words(), err));
        CHECK(err.empty());
        CHECK(std::string(state.phraseWords[0]) == "hospital");
        CHECK(std::string(state.phraseWords[23]) == "solution");
        CHECK(state.importBuf[0] == '\0');
    }
    // The demo phrase (first 24 wordlist words) is refused upfront.
    {
        WalletUiState state;
        std::vector<std::string> demo;
        for (int i = 0; i < 24; i++)
            demo.emplace_back(
                telim::wallet::kTonMnemonicWordlist[i]);
        CHECK(!applyImportWords(state, demo, err));
        CHECK(err.find("demo") != std::string::npos);
        CHECK(state.phraseWords[0][0] == '\0');
    }
    // Wrong count / non-wordlist word.
    {
        WalletUiState state;
        std::vector<std::string> words = vector0Words();
        words.pop_back();
        CHECK(!applyImportWords(state, words, err));
        words = vector0Words();
        words[5] = "notaword";
        CHECK(!applyImportWords(state, words, err));
        CHECK(err.find("Word 6") != std::string::npos);
    }
    // Loading from an absent phrase refuses; from the demo phrase
    // refuses; from the imported vector phrase loads.
    {
        WalletUiState empty;
        std::string loadErr;
        CHECK(!loadStateSigner(empty, loadErr).has_value());
        CHECK(loadErr.find("import") != std::string::npos);
        WalletUiState demo;
        for (int i = 0; i < 24; i++)
            std::snprintf(
                demo.phraseWords[i], sizeof demo.phraseWords[i], "%s",
                telim::wallet::kTonMnemonicWordlist[i]);
        CHECK(!loadStateSigner(demo, loadErr).has_value());
        CHECK(loadErr.find("demo") != std::string::npos);
        WalletUiState imported;
        CHECK(applyImportWords(imported, vector0Words(), err));
        auto signer = loadStateSigner(imported, loadErr);
        CHECK(signer.has_value());
        CHECK(signer->loaded());
    }
    endSection("tonwallet: import words");
}

void testRealSignerEndToEnd() {
    beginSection("tonwallet: real signer end-to-end");
    // Published ton-crypto vector 0, offline: the real BOC builder
    // + real Ed25519 signer produce a signed transfer whose embedded
    // signature verifies against the vector public key.
    std::vector<std::string> words = vector0Words();
    telim::wallet::SignerKeys keys;
    CHECK(telim::wallet::loadSignerKeys(words, "", keys) ==
          telim::wallet::KeyLoadResult::Ok);
    CHECK(keys.loaded());
    telim::wallet::TransferParams params;
    params.destination = kValidRecipient;
    params.amount_nano = 1'500'000'000LL;
    params.comment = "hi";
    params.seqno = 7;
    params.valid_until = 1'800'000'000;
    params.wallet_id = 698983191;
    params.bounce = true;
    std::string unsignedBoc =
        telim::wallet::buildUnsignedTransferBoc(params);
    CHECK(!unsignedBoc.empty());
    telim::wallet::WalletSigner signer(std::move(keys));
    std::string signedBoc;
    CHECK(signer.sign(unsignedBoc, signedBoc) ==
          telim::wallet::SignResult::Ok);
    CHECK(!signedBoc.empty());
    CHECK(signedBoc != unsignedBoc);
    // The signable payload is unchanged by embedding (A's invariant).
    std::vector<uint8_t> payload =
        telim::wallet::signablePayload(unsignedBoc);
    CHECK(payload.size() == 32);
    CHECK(payload == telim::wallet::signablePayload(signedBoc));
    // The embedded signature (first 512 bits of the root cell)
    // verifies against the vector public key.
    auto tree = telim::wallet::ParseBocTree(signedBoc);
    CHECK(tree.has_value());
    CHECK(tree->cells[tree->root].bits >= 512);
    const std::vector<uint8_t> &rootData =
        tree->cells[tree->root].data;
    CHECK(rootData.size() >= 64);
    std::vector<uint8_t> signature(rootData.begin(),
                                   rootData.begin() + 64);
    std::vector<uint8_t> pubkey;
    CHECK(hexToBytes(kVector0PubkeyHex, pubkey));
    CHECK(ed25519Verify(pubkey, payload, signature));
    // The full UI path with the real signer: import -> load -> build
    // -> sign -> submit (fake hook) -> Pending, and the captured
    // signed BOC verifies the same way.
    WalletUiState state = armedSendState();
    std::snprintf(state.commentBuf, sizeof state.commentBuf, "hi");
    std::string err;
    CHECK(applyImportWords(state, words, err));
    auto signer2 = loadStateSigner(state, err);
    CHECK(signer2.has_value());
    SignedTransfer captured;
    state.submitTransfer = [&](const SignedTransfer &t) {
        captured = t;
        return (int64_t)4242;
    };
    CHECK(submitSend(state, *signer2) == SendOutcome::Pending);
    CHECK(!captured.regularSignedBase64.empty());
    auto tree2 =
        telim::wallet::ParseBocTree(captured.regularSignedBase64);
    CHECK(tree2.has_value());
    CHECK(tree2->cells[tree2->root].bits >= 512);
    std::vector<uint8_t> signature2(
        tree2->cells[tree2->root].data.begin(),
        tree2->cells[tree2->root].data.begin() + 64);
    std::vector<uint8_t> payload2 = telim::wallet::signablePayload(
        captured.regularSignedBase64);
    // The UI-built BOC differs from the hand-built one only in
    // valid_until (now + 60 s), so its payload differs too — verify
    // the signature against its own payload.
    CHECK(ed25519Verify(pubkey, payload2, signature2));
    endSection("tonwallet: real signer end-to-end");
}

void testCollectibleMoveNft() {
    beginSection("tonwallet: collectible move via NFT builder");
    // The move builds a real TEP-62 NFT transfer (opcode 0x5FCC3D14)
    // to the user's own wallet — not a plain transfer to the item
    // contract. The body cell is found in the built BOC tree and
    // its new-owner field reads back as the user's wallet address.
    WalletUiState state = armedSendState();
    state.data.address = kValidRecipient;
    state.data.collectibles.push_back(
        telim::wallet::Collectible{"Gift", "gift", kZeroAddress, false});
    state.selectedCollectible = 0;
    FakeSigner fake;
    std::string capturedTx;
    state.submitTransaction = [&](const std::string &regular,
                                  const std::string &gasless) {
        capturedTx = regular;
        (void)gasless;
        return (int64_t)5150;
    };
    submitCollectibleMove(state, fake);
    CHECK(state.giftMoveState == GiftMoveState::Pending);
    CHECK(fake.calls == 1);
    CHECK(!capturedTx.empty());
    CHECK(capturedTx.rfind("SIGNED:", 0) == 0);
    std::string unsignedBoc =
        capturedTx.substr(std::strlen("SIGNED:"));
    auto tree = telim::wallet::ParseBocTree(unsignedBoc);
    CHECK(tree.has_value());
    // Scan the tree for the NFT body cell (opcode 0x5FCC3D14 first)
    // and decode its new-owner field: 32 opcode + 64 query_id + 2
    // addr_std tag + 1 anycast-absent + 8 workchain + 256 hash.
    bool foundBody = false;
    std::string ownerRaw;
    for (const auto &cell : tree->cells) {
        if (cell.bits < 363 || cell.data.size() < 46) continue;
        if (cell.data[0] != 0x5F || cell.data[1] != 0xCC ||
            cell.data[2] != 0x3D || cell.data[3] != 0x14)
            continue;
        foundBody = true;
        // query_id (bytes 4..12) must be the 0 we built with.
        bool queryZero = true;
        for (int i = 4; i < 12; i++)
            if (cell.data[i] != 0) queryZero = false;
        CHECK(queryZero);
        // Bits are MSB-first: tag at bits 96-97, anycast at 98,
        // workchain at bits 99-106, hash at bits 107-362.
        auto bitAt = [&cell](int n) {
            return (cell.data[n / 8] >> (7 - (n % 8))) & 1;
        };
        CHECK(bitAt(96) == 1 && bitAt(97) == 0);  // addr_std tag 10
        CHECK(bitAt(98) == 0);                    // no anycast
        int wc = 0;
        for (int i = 0; i < 8; i++) wc = (wc << 1) | bitAt(99 + i);
        if (wc >= 128) wc -= 256;
        std::string hash;
        for (int w = 0; w < 4; w++) {
            uint64_t part = 0;
            for (int i = 0; i < 64; i++)
                part = (part << 1) | (uint64_t)bitAt(107 + w * 64 + i);
            char buf[17];
            std::snprintf(buf, sizeof buf, "%016llx",
                          static_cast<unsigned long long>(part));
            hash += buf;
        }
        ownerRaw = std::to_string(wc) + ":" + hash;
        break;
    }
    CHECK(foundBody);
    CHECK(ownerRaw == kValidRecipientRaw);
    endSection("tonwallet: collectible move via NFT builder");
}

// ------------------------------------------------------------ routing
void testApplyUpdates() {
    beginSection("tonwallet: update routing");
    WalletUiState state;
    Json frame;
    CHECK(parseFrame(
        R"({"@type":"updateTonWalletState","state":{"@type":"tonWalletState","address":"EQAvSENDER","public_key":"AA==","gram_amount":2500000000,"is_being_created":false,"is_backup_enabled":true,"can_enable_backup":true,"can_export_phrase":true}})",
        frame));
    CHECK(applyTonWalletUpdate(state, frame));
    CHECK(state.data.address == "EQAvSENDER");
    CHECK(state.data.balanceNano == 2500000000LL);
    CHECK(state.backupEnabled == true);
    CHECK(state.hasData == true);
    CHECK(state.data.presence == telim::wallet::Presence::Ready);

    Json gasless;
    CHECK(parseFrame(
        R"({"@type":"updateTonWalletGaslessTransfersInfo","info":{"@type":"tonWalletGaslessTransfersInfo","left_count":3,"reset_date":1797000000,"relayer_address":"EQAvRELAYER"}})",
        gasless));
    CHECK(applyTonWalletUpdate(state, gasless));
    CHECK(state.hasGaslessTerms == true);
    CHECK(state.gaslessTerms.remainingFreeTransfers == 3);
    CHECK(state.gaslessTerms.relayer == "EQAvRELAYER");
    CHECK(state.gaslessResetDate == 1797000000);
    CHECK(state.gaslessTerms.eligible(100000000LL) == true);
    CHECK(state.gaslessTerms.eligible(50000000LL) == false);

    // Unknown update: not consumed, state untouched.
    Json other;
    CHECK(parseFrame(R"({"@type":"updateChatTitle","chat_id":1})", other));
    CHECK(!applyTonWalletUpdate(state, other));
    CHECK(state.data.address == "EQAvSENDER");
    endSection("tonwallet: update routing");
}

void testApplyResponses() {
    beginSection("tonwallet: response routing");
    // Confirmed transfer: transaction present -> Submitted + tx id,
    // journal reconciled, history row settled.
    WalletUiState state = armedSendState();
    FakeSigner fake;
    state.submitTransfer = [](const SignedTransfer &) {
        return (int64_t)4242;
    };
    CHECK(submitSignedTransfer(state, fake, "UkVH", "") ==
          SendOutcome::Pending);
    Json result;
    CHECK(parseFrame(
        R"({"@type":"tonWalletTransferResult","@extra":4242,"is_gasless":false,"msg_hash":"TU9DS0hBU0g=","transaction":{"@type":"tonWalletTransaction","id":"tx-abc","peer_address":"EQAvKxAMPLEAlice00000000000000000000000000000000","peer_user_id":0,"peer_domain":"","date":1796800000,"fee_amount":1000000,"is_suspected_spam":false,"state":{"@type":"tonWalletTransactionStateSucceeded","tx_hash":"hash-1"},"type":{"@type":"tonWalletTransactionTypeTransfer","amount":1500000000,"is_gasless":false,"comment":"","is_comment_encrypted":false}}})",
        result));
    CHECK(applyTonWalletResponse(state, result));
    CHECK(state.sendOutcome == SendOutcome::Submitted);
    CHECK(state.sendTxId == "tx-abc");
    CHECK(state.sendMsgHash == "TU9DS0hBU0g=");
    CHECK(state.pendingSends.size() == 1);
    CHECK(state.pendingSends[0].resolved == true);
    CHECK(state.pendingSends[0].txId == "tx-abc");
    CHECK(state.data.history[0].status == "Sent");
    CHECK(state.data.history[0].id == "tx-abc");

    // Pending transfer: transaction null -> stays Pending, msg_hash
    // kept for a later getTonWalletTransactionByMsgHash poll.
    WalletUiState pending = armedSendState();
    FakeSigner fake2;
    pending.submitTransfer = [](const SignedTransfer &) {
        return (int64_t)4243;
    };
    CHECK(submitSignedTransfer(pending, fake2, "UkVH", "") ==
          SendOutcome::Pending);
    Json result2;
    CHECK(parseFrame(
        R"({"@type":"tonWalletTransferResult","@extra":4243,"is_gasless":true,"msg_hash":"UEVORElOR0hBU0g=","transaction":null})",
        result2));
    CHECK(applyTonWalletResponse(pending, result2));
    CHECK(pending.sendOutcome == SendOutcome::Pending);
    CHECK(pending.sendMsgHash == "UEVORElOR0hBU0g=");
    CHECK(pending.pendingSends[0].resolved == false);
    CHECK(pending.data.history[0].status == "Pending");

    // Error frame for the in-flight send -> NotSent, journal row
    // marked failed instead of pending forever.
    WalletUiState failed = armedSendState();
    FakeSigner fake3;
    failed.submitTransfer = [](const SignedTransfer &) {
        return (int64_t)4244;
    };
    CHECK(submitSignedTransfer(failed, fake3, "UkVH", "") ==
          SendOutcome::Pending);
    Json err;
    CHECK(parseFrame(
        R"({"@type":"error","@extra":4244,"code":400,"message":"NOT_ENOUGH_FUNDS"})",
        err));
    CHECK(applyTonWalletResponse(failed, err));
    CHECK(failed.sendOutcome == SendOutcome::NotSent);
    CHECK(failed.sendMessage.find("NOT_ENOUGH_FUNDS") !=
          std::string::npos);
    CHECK(failed.pendingSends.empty());
    CHECK(failed.data.history[0].status == "Failed");

    // Unrelated @extra: not consumed, state untouched.
    WalletUiState idle = armedSendState();
    Json stray;
    CHECK(parseFrame(
        R"({"@type":"tonWalletTransferResult","@extra":9999,"is_gasless":false,"msg_hash":"WA==","transaction":null})",
        stray));
    CHECK(!applyTonWalletResponse(idle, stray));
    CHECK(idle.sendOutcome == SendOutcome::None);
    endSection("tonwallet: response routing");
}

}  // namespace

int main() {
    testTonWalletManager();
    testSendBuilders();
    testSubmitSignedTransfer();
    testConfirmGate();
    testSubmitSendBuilderGate();
    testSeqnoParsing();
    testSeqnoGating();
    testSeqnoInvalidationAndRouting();
    testGaslessRegularOnly();
    testImportWords();
    testRealSignerEndToEnd();
    testCollectibleMoveNft();
    testApplyUpdates();
    testApplyResponses();
    std::printf("test_wallet_sign: %d checks, %d failures\n", checks,
                failures);
    return failures ? 1 : 0;
}
