#pragma once

/// @file ble_notify_sender.h
/// @brief Link and send-registration lifecycle for outbound notifications.
///
/// A GATT stack such as BTstack is asked for permission to send by handing it
/// a registration object. The stack links that object into a list on the
/// *connection* and keeps it until it either invokes the callback or drops
/// the connection. The registration therefore outlives the transport that
/// asked for it, and re-submitting it while it is still linked is refused.
///
/// This class tracks who owns the registration so the transport can be torn
/// down and recreated at any point (FastLED#3955):
///
/// - Only `onSendReady()` or the end of the link that holds the registration
///   releases it. `detach()` drops payloads but never claims it back early.
/// - Events from a link other than the current one never touch the current
///   link's payloads.
///
/// The class does no locking. The caller must serialize every call with the
/// stack's own callbacks.

#include "fl/net/ble_notify_queue.h"
#include "fl/stl/int.h"

namespace fl {
namespace net {
namespace ble {

/// @tparam Stack Adapter over the GATT stack, providing:
///   - `bool requestToSend(u16 link)`: submit the single registration. The
///     stack may call `onSendReady()` before this returns.
///   - `size_t maxPayload(u16 link)`: bytes one notification can carry.
///   - `bool notify(u16 link, const u8* data, size_t size)`
template <typename Stack> class BleNotifySender {
  public:
    static constexpr u16 kNoLink = 0xffff;
    /// Attempts to deliver one payload before it is dropped, so a permanent
    /// refusal cannot retry forever and block everything queued behind it.
    static constexpr u8 kMaxRetries = 5;

    explicit BleNotifySender(const Stack &stack = Stack()) : mStack(stack) {}

    /// A peer connected. The newest link wins; payloads meant for an earlier
    /// peer are dropped.
    void connect(u16 link) {
        dropPayloads();
        mLink = link;
    }

    /// A link ended. Releases the registration if that link held it.
    void disconnect(u16 link) {
        if (mRegisteredLink == link) {
            mRegisteredLink = kNoLink;
        }
        if (mLink == link) {
            mLink = kNoLink;
            dropPayloads();
        }
        // The registration may have been stuck on the old link while the
        // current one had work queued.
        schedule();
    }

    /// The transport is going away. The stack may still hold the
    /// registration, so it stays accounted for.
    void detach() {
        mLink = kNoLink;
        dropPayloads();
    }

    /// Queue one complete response and arm the drain.
    /// @return false when not connected or the queue is full.
    bool push(const char *data, size_t size) {
        const bool queued = connected() && mQueue.push(data, size);
        // Arm even when full: an earlier scheduling attempt may have failed,
        // and nothing else retries it.
        schedule();
        return queued;
    }

    /// The stack invoked the registration, and so no longer holds it.
    void onSendReady() {
        const u16 granted = mRegisteredLink;
        mRegisteredLink = kNoLink;
        if (granted == mLink && connected() && !mQueue.empty()) {
            sendChunk();
        }
        schedule();
    }

    bool connected() const { return mLink != kNoLink; }
    u16 link() const { return mLink; }
    /// True while the stack holds the registration.
    bool registered() const { return mRegisteredLink != kNoLink; }
    /// Payloads abandoned after `kMaxRetries` refusals.
    u32 dropped() const { return mDropped; }

    Stack &stack() { return mStack; }

  private:
    void schedule() {
        if (!connected() || mQueue.empty() || registered()) {
            return;
        }
        // Record ownership first: the stack may call back before returning.
        mRegisteredLink = mLink;
        if (!mStack.requestToSend(mLink)) {
            mRegisteredLink = kNoLink;
        }
    }

    void sendChunk() {
        const size_t size = mQueue.chunkSize(mStack.maxPayload(mLink));
        if (mStack.notify(mLink, mQueue.chunkData(), size)) {
            mRetries = 0;
            mQueue.advance(size);
        } else if (++mRetries >= kMaxRetries) {
            mRetries = 0;
            ++mDropped;
            mQueue.dropFront();
        }
    }

    void dropPayloads() {
        mQueue.clear();
        mRetries = 0;
    }

    Stack mStack;
    BleNotifyQueue mQueue;
    u16 mLink = kNoLink;
    u16 mRegisteredLink = kNoLink;
    u32 mDropped = 0;
    u8 mRetries = 0;
};

} // namespace ble
} // namespace net
} // namespace fl
