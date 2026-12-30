// SPDX-License-Identifier: MIT
#include "BookmarkPage.h"

namespace Mattermost {
namespace {
struct Change {
    int start, end;
    QStringList lines;
};

// Bounded line LCS. For large inputs keep the common prefix and suffix
// and treat the middle as a single edit, preferring a conflict to data loss.
QVector<Change> changes(const QStringList& a, const QStringList& b)
{
    int n = a.size(), m = b.size(), first = 0;
    while (first < n && first < m && a[first] == b[first]) ++first;
    while (n > first && m > first && a[n-1] == b[m-1]) { --n; --m; }
    const int width = m - first + 1;
    if (qint64(n - first + 1) * width > 1000000)
        return {{first, n, b.mid(first, m - first)}};
    QVector<int> table((n - first + 1) * width);
    auto cell = [&](int i, int j) -> int& { return table[(i-first)*width + j-first]; };
    for (int i = n-1; i >= first; --i)
        for (int j = m-1; j >= first; --j)
            cell(i,j) = a[i] == b[j] ? 1 + cell(i+1,j+1) : qMax(cell(i+1,j), cell(i,j+1));
    QVector<Change> result;
    int i = first, j = first;
    while (i < n || j < m) {
        if (i < n && j < m && a[i] == b[j]) { ++i; ++j; continue; }
        Change edit{i, i, {}};
        while ((i < n || j < m) && !(i < n && j < m && a[i] == b[j])) {
            if (j == m || (i < n && cell(i+1,j) >= cell(i,j+1))) ++i;
            else edit.lines << b[j++];
        }
        edit.end = i;
        result.append(edit);
    }
    return result;
}
}

QString BookmarkPage::merge(const QString& base, const QString& local, const QString& remote)
{
    if (local == base || local == remote) return remote;
    if (remote == base) return local;
    const auto lines = base.split('\n');
    const auto left = changes(lines, local.split('\n'));
    const auto right = changes(lines, remote.split('\n'));
    int i = 0, j = 0, pos = 0;
    QStringList out;
    while (i < left.size() || j < right.size()) {
        const bool useLeft = j == right.size() || (i < left.size() && left[i].start <= right[j].start);
        const auto& edit = useLeft ? left[i] : right[j];
        if (i < left.size() && j < right.size()) {
            const auto& other = useLeft ? right[j] : left[i];
            if (edit.start == other.start && edit.end == other.end && edit.lines == other.lines) ++j;
            else if (edit.end > other.start || edit.start == other.start)
                return QStringLiteral("<<<<<<< LOCAL\n") + local + QStringLiteral("\n=======\n")
                    + remote + QStringLiteral("\n>>>>>>> SERVER");
        }
        while (pos < edit.start) out << lines[pos++];
        out << edit.lines;
        pos = edit.end;
        if (useLeft) ++i;
        else ++j;
    }
    while (pos < lines.size()) out << lines[pos++];
    return out.join('\n');
}
}
