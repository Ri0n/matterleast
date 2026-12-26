// SPDX-License-Identifier: MIT
#pragma once

#include <string>
#include <vector>

namespace Mattermost {

// Frontends own a stable, ordered snapshot of targets and handle activation.
// The selector needs no window, Qt event loop, or URL handling.
class LinkHints {
public:
    explicit LinkHints(int count, char excluded = 0)
    {
        if (count <= 0) return;
        // Expand the first shortest leaf. All codes remain prefix-free and
        // their lengths differ by at most one even for a crowded viewport.
        std::vector<std::string> leaves(1);
        int first = 0;
        do {
            const auto base = leaves[first++];
            for (char key : alphabet()) {
                if (key == excluded) continue;
                leaves.push_back(base + key);
                if (int(leaves.size()) - first == count) break;
            }
        } while (int(leaves.size()) - first < count);
        codes.assign(leaves.begin() + first, leaves.end());
    }

    const std::string& label(int index) const { return codes.at(index); }
    bool matches(int index) const { return label(index).compare(0, prefix.size(), prefix) == 0; }
    static bool isHintKey(char32_t key) { return normalize(key) != 0; }
    int typed() const { return int(prefix.size()); }
    void backspace() { if (!prefix.empty()) prefix.pop_back(); }

    // Return the selected index, or -1 while waiting. Ignore invalid input.
    int type(char32_t key)
    {
        const auto letter = normalize(key);
        if (!letter) return -1;
        prefix += letter;
        for (int i = 0; i < int(codes.size()); ++i) {
            if (matches(i))
                return prefix == codes[i] ? i : -1;
        }
        backspace();
        return -1;
    }

private:
    static const std::string& alphabet()
    {
        static const std::string keys = "ASDFGHJKL";
        return keys;
    }

    static char normalize(char32_t key)
    {
        if (key >= 'a' && key <= 'z') key -= 'a' - 'A';
        if (key >= U'а' && key <= U'я') key -= U'а' - U'А';
        constexpr char32_t russian[] = U"ФЫВАПРОЛД";
        for (std::size_t i = 0; i < alphabet().size(); ++i)
            if (key == char32_t(alphabet()[i]) || key == russian[i]) return alphabet()[i];
        return 0;
    }

    std::vector<std::string> codes;
    std::string prefix;
};

} // namespace Mattermost
