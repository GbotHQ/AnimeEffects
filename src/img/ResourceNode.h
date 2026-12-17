#ifndef IMG_RESOURCENODE_H
#define IMG_RESOURCENODE_H

#include <QRect>
#include "util/TreeNodeBase.h"
#include "util/TreeIterator.h"
#include "util/NonCopyable.h"
#include "img/ResourceHandle.h"

namespace img {

class ResourceNode: public util::TreeNodeBase<ResourceNode>, private util::NonCopyable {
public:
    typedef util::TreeNodeBase<ResourceNode>::Children ChildrenType;
    typedef util::TreeIterator<ResourceNode, ChildrenType::Iterator> Iterator;
    typedef util::TreeIterator<const ResourceNode, ChildrenType::ConstIterator> ConstIterator;

    /// @param aIdentityId the stable layer id this node is matched by when its
    ///        source file is reimported (see ResourceData::identityId). Empty for
    ///        sources that carry no stable id -- ORA, older PSDs, non-Photoshop
    ///        writers -- where the identifier is the only identity available.
    ResourceNode(const QString& aIdentifier, const QString& aIdentityId = QString());
    virtual ~ResourceNode();

    ResourceData& data() { return *mHandle; }
    const ResourceData& data() const { return *mHandle; }
    void swapData(ResourceHandle& aRhs);
    ResourceHandle updateHandle(XCMemBlock aGrabbedImage, const QRect& aRect);

    ResourceHandle handle() const { return mHandle; }

    // A new node tree whose nodes share this tree's ResourceData handles.
    // Used by an export snapshot: the frozen document renders the same pixels
    // while resource edits on the live document swap handles instead of
    // mutating the shared data. The caller owns the returned tree.
    ResourceNode* cloneSharedData() const;

    bool isReferenced() const { return mHandle.referenceCount() > 1; }
    bool isKeeped() const { return mHandle.originKeepingCount() > 0; }
    int getCountOfSameSiblings() const;

    void setAbandon(bool aIsAbandoned) { mIsAbandoned = aIsAbandoned; }
    bool isAbandoned() const { return mIsAbandoned; }

    QString treePath() const;

private:
    ResourceHandle mHandle;
    bool mIsAbandoned;
};

} // namespace img

#endif // IMG_RESOURCENODE_H
