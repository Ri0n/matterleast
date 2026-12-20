#pragma once

#include <QtPlugin>

class QWidget;

namespace MatterLeast::PluginApi {

// Optional QWidget dynamic property (SDK 1.2). The avatar holds a
// QVariantMap of plugin IDs to requested right overhang in logical pixels.
// Only the host adjusts layout; each plugin removes its own entry whenever
// its decoration is hidden or destroyed. The host uses the largest request.
inline constexpr char ProfileAvatarRightOverhangProperty[] = "matterleastProfileAvatarRightOverhang";

/**
 * Optional desktop extension for decorations of the user's own sidebar avatar.
 *
 * The host supplies the stable avatar as a Qt QWidget, never a core UI type.
 * Its parent is the sidebar header, which also bounds any sibling decoration.
 * The avatar is disabled when no profile is available. Do not change the
 * avatar, its layout or its ordinary profile/presence interaction. Keep any
 * interactive decoration within the header and handle input only on its shape.
 * A decoration extending to the right may request space from the host via
 * ProfileAvatarRightOverhangProperty; do not change the layout directly.
 *
 * Like MainWindowOverlayInterface, the plugin owns its decoration and must
 * remove event filters and destroy plugin widgets in disable(), before unload.
 * The host attaches each newly enabled instance to existing avatars.
 */
class ProfileAvatarOverlayInterface
{
public:
    virtual ~ProfileAvatarOverlayInterface() = default;
    virtual void attachToProfileAvatar(QWidget* avatar) = 0;
};

} // namespace MatterLeast::PluginApi

#define MATTERLEAST_PROFILE_AVATAR_OVERLAY_IID \
    "io.github.Ri0n.MatterLeast.ProfileAvatarOverlay/1.0"
Q_DECLARE_INTERFACE(MatterLeast::PluginApi::ProfileAvatarOverlayInterface,
                    MATTERLEAST_PROFILE_AVATAR_OVERLAY_IID)
