#pragma once

#include <QList>
#include <QString>

namespace MatterLeast::PluginApi {

// Transport-independent status. All fields describe the local Calls session.
enum class CallsState {
    Idle,
    Connecting,
    Connected,
    Leaving,
    Failed
};

// A terminal result may still have a visible window, but it does not
// reserve the next call. Leaving remains busy until teardown completes.
inline constexpr bool canStartCall(CallsState state)
{
    return state == CallsState::Idle || state == CallsState::Failed;
}

struct CallsParticipant {
    QString userId;
    QString sessionId;
    // The server starts each newly joined session muted.
    bool microphoneMuted = true;
    // Appended to preserve existing CallsParticipant aggregate initializers.
    QString displayName = {};
};

struct CallsSnapshot {
    CallsState state = CallsState::Idle;
    QString accountId;
    QString channelId;
    QString callId;
    bool microphoneMuted = false;
    QList<CallsParticipant> participants;
    QString errorMessage;
};

} // namespace MatterLeast::PluginApi
