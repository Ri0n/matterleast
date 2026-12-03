#pragma once

#include <memory>
#include <QPointer>

namespace Mattermost {

class BackendPost;
class PostRepository;

// An owning reference to one concrete body, not to its logical post ID.
// Canonical bodies participate in repository residency/revalidation policy;
// snapshots have the same ownership semantics without entering that policy.
class PostResidencyLease
{
public:
    PostResidencyLease() = default;
    ~PostResidencyLease();

    PostResidencyLease(const PostResidencyLease&) = delete;
    PostResidencyLease& operator=(const PostResidencyLease&) = delete;
    PostResidencyLease(PostResidencyLease&& other) noexcept;
    PostResidencyLease& operator=(PostResidencyLease&& other) noexcept;

    explicit operator bool() const { return bool(body); }
    const BackendPost* get() const { return body.get(); }
    void reset();

private:
    friend class PostRepository;
    PostResidencyLease(PostRepository* repository,
                       std::shared_ptr<const BackendPost> body);

    QPointer<PostRepository> repository;
    std::shared_ptr<const BackendPost> body;
};

} // namespace Mattermost
