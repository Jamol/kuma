/* Copyright (c) 2014-2019, Fengping Bao <jamol@live.com>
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
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */


#include "WSConnection.h"
#include "libkev/src/utils/utils.h"

#include <algorithm>
#include <vector>

using namespace kuma;
using namespace kuma::ws;

namespace {

// splits a comma separated list, ignoring separators inside quoted strings
std::vector<std::string> split_list(const std::string &s)
{
    std::vector<std::string> out;
    size_t start = 0;
    bool quoted = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (quoted && c == '\\' && i + 1 < s.size()) {
            ++i;
        } else if (c == '"') {
            quoted = !quoted;
        } else if (c == ',' && !quoted) {
            out.emplace_back(s, start, i - start);
            start = i + 1;
        }
    }
    out.emplace_back(s, start, std::string::npos);
    return out;
}

std::string extension_token(const std::string &entry)
{
    size_t begin = 0;
    size_t end = entry.find(';');
    if (end == std::string::npos) {
        end = entry.size();
    }
    while (begin < end && (entry[begin] == ' ' || entry[begin] == '\t')) {
        ++begin;
    }
    while (end > begin && (entry[end - 1] == ' ' || entry[end - 1] == '\t')) {
        --end;
    }
    return entry.substr(begin, end - begin);
}

} // namespace

bool WSConnection::isExtensionOffered(const HttpHeader &offer_headers, const std::string &answer)
{
    if (answer.empty()) {
        return true;
    }
    std::vector<std::string> offered;
    for (auto const &kv : offer_headers.getHeaders()) {
        if (kev::is_equal(kv.first, kSecWebSocketExtensions)) {
            for (auto &entry : split_list(kv.second)) {
                auto token = extension_token(entry);
                if (!token.empty()) {
                    offered.push_back(std::move(token));
                }
            }
        }
    }
    for (auto &entry : split_list(answer)) {
        auto token = extension_token(entry);
        // RFC 6455, 4.1: an answer naming an extension that was not offered in
        // the client's handshake (or an empty list entry) fails the connection.
        // The token comparison is exact, the same rule the extension handler
        // applies when it negotiates the answer.
        if (token.empty() ||
            std::find(offered.begin(), offered.end(), token) == offered.end()) {
            return false;
        }
    }
    return true;
}

WSConnection::WSConnection()
{
    
}

KMError WSConnection::setSubprotocol(const std::string& subprotocol)
{
    subprotocol_ = subprotocol;
    return KMError::NOERR;
}

KMError WSConnection::setExtensions(const std::string& extensions)
{
    extensions_ = extensions;
    return KMError::NOERR;
}

void WSConnection::onStateOpen()
{
    setState(State::OPEN);
    if (open_cb_) open_cb_(KMError::NOERR);
}

void WSConnection::onStateError(KMError err)
{
    setState(State::IN_ERROR);
    if(error_cb_) error_cb_(err);
}
