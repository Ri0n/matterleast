/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 */

#include "LongListCore.h"

#include <algorithm>
#include <cmath>

namespace Mattermost {
namespace {
int boundedHeight(int height) { return std::max(1, height); }
}

void LongListCore::reset(int count, int height)
{
    count = std::max(0, count);
    height = boundedHeight(height);
    values.fill(height, count);
    rebuildFenwick();
}

void LongListCore::resize(int count, int height)
{
    count = std::max(0, count);
    const int previous = size();
    if (previous == count)
        return;
    values.resize(count);
    for (int index = previous; index < count; ++index)
        values[index] = boundedHeight(height);
    rebuildFenwick();
}

void LongListCore::insert(int first, int count, int height)
{
    first = std::max(0, std::min(first, static_cast<int>(values.size())));
    count = std::max(0, count);
    height = boundedHeight(height);
    if (!count)
        return;
    values.insert(first, count, height);
    rebuildFenwick();
}

void LongListCore::remove(int first, int count)
{
    first = std::max(0, std::min(first, static_cast<int>(values.size())));
    count = std::max(0, std::min(count, static_cast<int>(values.size()) - first));
    if (!count)
        return;
    values.remove(first, count);
    rebuildFenwick();
}

int LongListCore::value(int index) const
{
    return index >= 0 && index < values.size() ? values.at(index) : 0;
}

void LongListCore::setValue(int index, int value)
{
    if (index < 0 || index >= values.size()) {
        return;
    }
    value = boundedHeight(value);
    const qint64 delta = static_cast<qint64>(value) - values.at(index);
    if (delta == 0) {
        return;
    }
    values[index] = value;
    add(index, delta);
}

void LongListCore::add(int index, qint64 delta)
{
    for (qint64 pos = qint64(index) + 1; pos < fenwick.size(); pos += pos & -pos) {
        fenwick[static_cast<int>(pos)] += delta;
    }
}

void LongListCore::rebuildFenwick()
{
    fenwick.fill(0, values.size() + 1);
    // Each node contributes its completed sum once to its parent.
    // Structural changes rebuild in O(n), rather than n point updates.
    for (int pos = 1; pos <= size(); ++pos) {
        fenwick[pos] += values.at(pos - 1);
        const qint64 parent = qint64(pos) + (pos & -pos);
        if (parent < fenwick.size())
            fenwick[static_cast<int>(parent)] += fenwick.at(pos);
    }
}

qint64 LongListCore::prefixHeight(int count) const
{
    count = std::max(0, std::min(count, static_cast<int>(values.size())));
    qint64 result = 0;
    for (int pos = count; pos > 0; pos -= pos & -pos) {
        result += fenwick.at(pos);
    }
    return result;
}

int LongListCore::indexAtPixel(qint64 pixel) const
{
    if (values.isEmpty()) {
        return -1;
    }

    const qint64 total = totalHeight();
    if (total <= 0) {
        return 0;
    }
    pixel = std::max<qint64>(0, std::min(pixel, total - 1));

    int index = 0;
    qint64 accumulated = 0;
    int bit = 1;
    while (bit <= size() / 2) {
        bit <<= 1;
    }

    for (; bit != 0; bit >>= 1) {
        const qint64 next = qint64(index) + bit;
        if (next < fenwick.size() && accumulated + fenwick.at(static_cast<int>(next)) <= pixel) {
            index = static_cast<int>(next);
            accumulated += fenwick.at(static_cast<int>(next));
        }
    }

    return std::min(index, static_cast<int>(values.size()) - 1);
}

LongListCore::Range LongListCore::visibleRange(qint64 top, int viewportHeight) const
{
    Range result;
    if (size() <= 0 || viewportHeight <= 0) {
        return result;
    }

    const qint64 bottom = std::min<qint64>(totalHeight() - 1,
        top + std::max(0, viewportHeight - 1));
    result.first = indexAtPixel(top);
    result.last = indexAtPixel(bottom);
    return result;
}

LongListCore::Range LongListCore::desiredRange(qint64 top, int viewportHeight, int bufferScreens) const
{
    Range result;
    if (size() <= 0 || viewportHeight <= 0) {
        return result;
    }

    const qint64 buffer = static_cast<qint64>(viewportHeight) * bufferScreens;
    const qint64 firstPixel = std::max<qint64>(0, top - buffer);
    const qint64 lastPixel = std::min<qint64>(totalHeight() - 1,
        top + viewportHeight + buffer - 1);
    result.first = indexAtPixel(firstPixel);
    result.last = indexAtPixel(std::max(firstPixel, lastPixel));

    // Estimate screen capacity from the average height of the visible rows.
    // Unknown rows retain their estimated height; measurements refine the margin
    // through the normal geometry sync. Keep at least one neighbour for tall posts.
    Range visible;
    const qint64 visibleBottom = std::min<qint64>(totalHeight() - 1,
        top + std::max(0, viewportHeight - 1));
    visible.first = indexAtPixel(top);
    visible.last = indexAtPixel(visibleBottom);
    if (visible.isValid()) {
        const qint64 rowHeightSum = prefixHeight(visible.last + 1)
            - prefixHeight(visible.first);
        const qint64 numerator = qint64(viewportHeight) * visible.count();
        const qint64 denominator = 2 * std::max<qint64>(1, rowHeightSum);
        const int margin = static_cast<int>(std::clamp<qint64>(
            (numerator + denominator - 1) / denominator, 1, size()));
        result.first = std::min(result.first,
                                std::max(0, visible.first - margin));
        result.last = std::max(result.last,
                               std::min(size() - 1,
                                        visible.last + std::min(margin, size() - 1 - visible.last)));
    }
    return result;
}

LongListCore::Range LongListCore::boundedAround(int center, int count) const
{
    Range result;
    if (size() <= 0 || center < 0 || center >= size() || count <= 0) {
        return result;
    }
    count = std::min(count, size());
    int first = center - (count - 1) / 2;
    first = std::max(0, std::min(first, size() - count));
    result.first = first;
    result.last = first + count - 1;
    return result;
}

LongListCore::Range LongListCore::clampToBudget(const Range& range, int preferredCenter, int budget) const
{
    if (!range.isValid() || range.count() <= budget) {
        return range;
    }
    preferredCenter = std::max(range.first, std::min(range.last, preferredCenter));
    Range result = boundedAround(preferredCenter, budget);
    result.first = std::max(result.first, range.first);
    result.last = std::min(result.last, range.last);
    return result;
}

qint64 LongListCore::alignedOffset(int index, Alignment alignment, qint64 currentTop, int viewportHeight) const
{
    if (index < 0 || index >= size()) {
        return currentTop;
    }

    const qint64 itemTop = prefixHeight(index);
    const qint64 itemBottom = prefixHeight(index + 1);
    const qint64 itemHeight = value(index);
    viewportHeight = std::max(0, viewportHeight);
    const qint64 currentBottom = currentTop + viewportHeight;

    switch (alignment) {
    case Alignment::Top:
        return itemTop;
    case Alignment::Center:
        // A widget that does not fit has no useful visual centre: clipping its
        // beginning hides the context the user navigated to. Show its beginning
        // instead, while ordinary rows stay genuinely centred.
        if (itemHeight >= viewportHeight) {
            return itemTop;
        }
        return itemTop - (viewportHeight - itemHeight) / 2;
    case Alignment::Bottom:
        return itemBottom - viewportHeight;
    case Alignment::EnsureVisible:
        if (itemTop < currentTop) {
            return itemTop;
        }
        if (itemBottom > currentBottom) {
            return itemBottom - viewportHeight;
        }
        return currentTop;
    }
    return currentTop;
}

bool LongListCore::captureSemanticAnchorFraction(int index, SemanticAnchorPoint point,
                                                  qint64 offset, int viewportHeight, qreal& fraction) const
{
    if (index < 0 || index >= size() || viewportHeight <= 0) {
        return false;
    }
    const qint64 h = value(index);
    const qint64 itemAnchor = prefixHeight(index)
        + (point == SemanticAnchorPoint::ItemCenter ? h / 2 : h);
    const qint64 viewportAnchor = offset
        + (point == SemanticAnchorPoint::ItemCenter
            ? viewportHeight / 2 : viewportHeight);
    fraction = static_cast<qreal>(itemAnchor - viewportAnchor)
        / static_cast<qreal>(viewportHeight);
    return true;
}

LongListCore::ViewAnchor LongListCore::captureAnchor(qint64 offset, bool stickyEnd) const
{
    ViewAnchor anchor;
    if (size() <= 0) {
        return anchor;
    }

    if (stickyEnd) {
        anchor.kind = ViewAnchor::Bottom;
        return anchor;
    }

    const int index = indexAtPixel(offset);
    if (index < 0) {
        return anchor;
    }
    anchor.kind = ViewAnchor::Item;
    anchor.index = index;
    anchor.offsetInsideItem = offset - prefixHeight(index);
    return anchor;
}


qint64 LongListCore::maximumOffset(int viewportHeight) const
{
    return std::max<qint64>(0, totalHeight() - viewportHeight);
}

qint64 LongListCore::restoreAnchor(const ViewAnchor& anchor, qint64 currentOffset,
                                  int viewportHeight) const
{
    if (anchor.kind == ViewAnchor::Bottom)
        return maximumOffset(viewportHeight);
    if (anchor.kind == ViewAnchor::Item && anchor.index >= 0 && anchor.index < size())
        return prefixHeight(anchor.index) + anchor.offsetInsideItem;
    return currentOffset;
}

qint64 LongListCore::seekOffset(int index, int viewportHeight) const
{
    return prefixHeight(index) + value(index) / 2 - viewportHeight / 2;
}

LongListCore::Range LongListCore::seekRange(int target, int seedCount, bool targetMaterialized,
                                           qint64 effectiveTop, int viewportHeight, int bufferScreens) const
{
    if (target < 0 || target >= size())
        return {};
    if (!targetMaterialized)
        return boundedAround(target, seedCount);
    const qint64 buffer = qint64(viewportHeight) * bufferScreens;
    const qint64 firstPixel = std::max<qint64>(0, effectiveTop - buffer);
    const qint64 lastPixel = std::min<qint64>(totalHeight() - 1,
        effectiveTop + viewportHeight + buffer - 1);
    Range result{indexAtPixel(firstPixel), indexAtPixel(lastPixel)};
    const Range minimum = boundedAround(target, seedCount);
    if (minimum.isValid()) {
        result.first = std::min(result.first, minimum.first);
        result.last = std::max(result.last, minimum.last);
    }
    return result;
}

int LongListCore::logicalTarget(qint64 top, int viewportHeight) const
{
    if (size() <= 0)
        return -1;
    const qint64 center = std::min<qint64>(std::max<qint64>(0, totalHeight() - 1),
        top + std::max(0, viewportHeight / 2));
    return indexAtPixel(center);
}

long double LongListCore::itemTopFraction(int index, qint64 offset, int viewportHeight) const
{
    return static_cast<long double>(prefixHeight(index) - offset)
        / static_cast<long double>(std::max(1, viewportHeight));
}

qint64 LongListCore::lockedOffset(int index, int viewportHeight, long double topFraction,
                                  bool explicitAnchor, SemanticAnchorPoint point,
                                  long double semanticFraction) const
{
    const int viewHeight = std::max(1, viewportHeight);
    const long double desiredViewportY = explicitAnchor
        ? ((point == SemanticAnchorPoint::ItemBottom
                ? static_cast<long double>(viewHeight)
                : static_cast<long double>(viewHeight) / 2)
            + semanticFraction * viewHeight)
        : (topFraction * viewHeight);
    const qint64 itemAnchor = prefixHeight(index)
        + (explicitAnchor
            ? (point == SemanticAnchorPoint::ItemBottom ? value(index) : value(index) / 2)
            : 0);
    return itemAnchor - static_cast<qint64>(std::llround(desiredViewportY));
}

} // namespace Mattermost
