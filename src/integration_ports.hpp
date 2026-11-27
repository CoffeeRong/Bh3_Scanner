#pragma once
// Interface sketch only. No implementation, credentials or networking.
// Not connected to the diagnostic GUI, decoder, vault, or Session.
#include <cstdint>
#include <functional>

namespace bh3_scanner::integration {
// Opaque identifiers refer to records owned by the future implementation.
// These are process-local handles, not raw QR payloads, tokens or account data.
struct AccountRef { std::uint64_t value = 0; };
struct DetectedQrRef { std::uint64_t value = 0; };
struct OperationRef { std::uint64_t value = 0; };
enum class Outcome { Success, Rejected, Expired, Cancelled, Unavailable, Error };
struct Result { Outcome outcome = Outcome::Error; };
using Completion = std::function<void(Result)>;

// Future adapter boundary. Callbacks may occur asynchronously; the caller must
// marshal them onto its owning thread and guard them with the session generation.
// Cancellation requests do not guarantee an already-queued callback won't run.
// Ownership, lifetimes, error detail redaction, channel rules, and transport
// behavior must be defined by the implementer before an adapter is connected.
class LoginFlowPort {
public:
    virtual ~LoginFlowPort() = default;
    virtual OperationRef beginScan(AccountRef account, DetectedQrRef qr, Completion done) = 0;
    virtual OperationRef beginConfirmation(AccountRef account, DetectedQrRef qr, Completion done) = 0;
    virtual void cancel(OperationRef operation) = 0;
};
}
