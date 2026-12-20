#pragma once

#include <QtPlugin>

class QWidget;

namespace MatterLeast::PluginApi {

/**
 * Optional desktop extension for decorations of the user's own sidebar avatar.
 *
 * The host supplies the stable avatar as a Qt QWidget, never a core UI type.
 * Its parent is the sidebar header, which also bounds any sibling decoration.
 * The avatar is disabled when no profile is available. Do not change the
 * avatar, its layout or its ordinary profile/presence interaction. Keep any
 * interactive decoration within the header and handle input only on its shape.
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
