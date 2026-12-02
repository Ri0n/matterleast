#include "ChannelTree.h"

#include "backend/Backend.h"

namespace Mattermost {

Backend* ChannelTree::backendInstance() const
{
    return backendForAccount(boundAccountId());
}

} // namespace Mattermost
