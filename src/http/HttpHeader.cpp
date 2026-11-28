/* Copyright © 2017, Fengping Bao <jamol@live.com>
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

#include "HttpHeader.h"
#include "libkev/src/utils/kmtrace.h"
#include "libkev/src/utils/utils.h"
#include "utils/utils.h"

#include <sstream>
#include <algorithm>

using namespace kuma;

namespace {

bool parse_content_length(const std::string &value, uint64_t &out)
{
    const char *data = value.data();
    size_t len = value.size();
    auto trim_ows = [](const char *&s, size_t &l) {
        while (l > 0 && (*s == ' ' || *s == '\t')) {
            ++s;
            --l;
        }
        while (l > 0 && (s[l - 1] == ' ' || s[l - 1] == '\t')) {
            --l;
        }
    };

    bool found = false;
    uint64_t result = 0;
    size_t pos = 0;
    for (;;) {
        size_t comma = pos;
        while (comma < len && data[comma] != ',') {
            ++comma;
        }
        const char *seg = data + pos;
        size_t seg_len = comma - pos;
        trim_ows(seg, seg_len);
        uint64_t val = 0;
        if (!to_uint64(seg, seg_len, val)) {
            return false;
        }
        if (found && val != result) {
            return false;
        }
        result = val;
        found = true;
        if (comma >= len) {
            break;
        }
        pos = comma + 1;
    }
    if (!found) {
        return false;
    }
    out = result;
    return true;
}

bool parse_transfer_encoding(const std::string &value, bool &chunked)
{
    const char *data = value.data();
    size_t len = value.size();
    auto trim_ows = [](const char *&s, size_t &l) {
        while (l > 0 && (*s == ' ' || *s == '\t')) {
            ++s;
            --l;
        }
        while (l > 0 && (s[l - 1] == ' ' || s[l - 1] == '\t')) {
            --l;
        }
    };

    bool last_is_chunked = false;
    size_t pos = 0;
    for (;;) {
        size_t comma = pos;
        while (comma < len && data[comma] != ',') {
            ++comma;
        }
        const char *seg = data + pos;
        size_t seg_len = comma - pos;
        trim_ows(seg, seg_len);
        if (seg_len == 0) {
            return false;
        }
        size_t semi = 0;
        while (semi < seg_len && seg[semi] != ';') {
            ++semi;
        }
        const char *name = seg;
        size_t name_len = semi;
        trim_ows(name, name_len);
        if (name_len == 0) {
            return false;
        }
        bool is_chunked = kev::is_equal(std::string(name, name_len), strChunked);
        if (is_chunked) {
            if (semi < seg_len) {       // "chunked" does not take parameters
                return false;
            }
            if (comma < len) {          // chunked must be the final coding
                return false;
            }
        }
        last_is_chunked = is_chunked;
        if (comma >= len) {
            break;
        }
        pos = comma + 1;
    }
    chunked = last_is_chunked;
    return true;
}

}


HttpHeader::HttpHeader(bool is_outgoing, bool is_http2)
: is_http2_(is_http2), is_outgoing_(is_outgoing)
{
    
}

KMError HttpHeader::addHeader(std::string name, std::string value)
{
    if(name.empty()) {
        return KMError::INVALID_PARAM;
    }
    
    if (kev::is_equal(name, strContentLength)) {
        uint64_t c_len = 0;
        if (!parse_content_length(value, c_len) || c_len > kMaxContentLength) {
            KM_ERRTRACE(std::string("HttpHeader::addHeader, invalid Content-Length: ") << value);
            return KMError::INVALID_PARAM;
        }
        // RFC 7230 3.3.2: conflicting duplicates are a request smuggling vector,
        // only identical repeats may be collapsed.
        if (has_content_length_ && c_len != content_length_) {
            KM_ERRTRACE(std::string("HttpHeader::addHeader, conflicting Content-Length: ")
                        << content_length_ << " vs " << c_len);
            return KMError::INVALID_PARAM;
        }
        if (!is_outgoing_ && hasHeader(strTransferEncoding)) {
            KM_ERRTRACE(std::string("HttpHeader::addHeader, Content-Length after Transfer-Encoding: ")
                        << getHeader(strTransferEncoding));
            return KMError::INVALID_PARAM;
        }
        has_content_length_ = true;
        content_length_ = static_cast<size_t>(c_len);
        if (is_outgoing_ && is_chunked_) {
            return KMError::NOERR;
        }
    } else if (kev::is_equal(name, strTransferEncoding)) {
        if (is_http2_) { // no chunked framing in HTTP/2, body length comes from DATA frames
            return KMError::NOERR;
        }
        bool chunked = false;
        if (!parse_transfer_encoding(value, chunked)) {
            KM_ERRTRACE(std::string("HttpHeader::addHeader, invalid Transfer-Encoding: ") << value);
            return KMError::INVALID_PARAM;
        }
        if (is_chunked_) {
            KM_ERRTRACE(std::string("HttpHeader::addHeader, chunked is not the final coding: ")
                        << getHeader(strTransferEncoding) << " / " << value);
            return KMError::INVALID_PARAM;
        }
        if (is_outgoing_) {
            if (has_content_length_) {
                removeHeader(strContentLength);
            }
        } else if (has_content_length_) {
            KM_ERRTRACE(std::string("HttpHeader::addHeader, Transfer-Encoding after Content-Length: ")
                        << value);
            return KMError::INVALID_PARAM;
        }
        is_chunked_ = chunked;
    }
    
    if (is_http2_) {
        transform(name.begin(), name.end(), name.begin(), ::tolower);
        if (name[0] == ':') { // H2 pseudo header
            auto kv = std::make_pair(std::move(name), std::move(value));
            header_vec_.insert(header_vec_.begin(), std::move(kv));
            return KMError::NOERR;
        }
    }
    header_vec_.emplace_back(std::move(name), std::move(value));
    
    return KMError::NOERR;
}

KMError HttpHeader::addHeader(std::string name, uint32_t value)
{
    return addHeader(std::move(name), std::to_string(value));
}

bool HttpHeader::removeHeader(const std::string &name)
{
    bool removed = false;
    auto it = header_vec_.begin();
    while (it != header_vec_.end()) {
        if (kev::is_equal(it->first, name)) {
            it = header_vec_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    
    return removed;
}

bool HttpHeader::removeHeaderValue(const std::string &name, const std::string &value)
{
    bool removed = false;
    auto it = header_vec_.begin();
    while (it != header_vec_.end()) {
        bool erased = false;
        if (kev::is_equal(it->first, name)) {
            if (kev::remove_token(it->second, value, ',')) {
                removed = true;
                if (it->second.empty()) {
                    it = header_vec_.erase(it);
                    erased = true;
                }
            }
        }
        if (!erased) {
            ++it;
        }
    }
    
    return removed;
}

bool HttpHeader::hasHeader(const std::string &name) const
{
    for (auto const &kv : header_vec_) {
        if (kev::is_equal(kv.first, name)) {
            return true;
        }
    }
    return false;
}

const std::string& HttpHeader::getHeader(const std::string &name) const
{
    for (auto const &kv : header_vec_) {
        if (kev::is_equal(kv.first, name)) {
            return kv.second;
        }
    }
    return EmptyString;
}

bool HttpHeader::isUpgradeHeader() const
{
    return hasHeader(strUpgrade) && kev::contains_token(getHeader("Connection"), strUpgrade, ',');
}

void HttpHeader::processHeader()
{
    has_body_ = is_chunked_ || (has_content_length_ && content_length_ > 0);
}

void HttpHeader::processHeader(int status_code, const std::string &req_method)
{
    if (kev::is_equal(req_method, "HEAD")) {
        has_body_ = false;
        return;
    }
    if (kev::is_equal(req_method, "CONNECT") && status_code >= 200 && status_code <= 299) {
        has_body_ = false;
        return;
    }
    if ((status_code >= 100 && status_code <= 199) || status_code == 204 || status_code == 304) {
        has_body_ = false;
        return;
    }
    has_body_ = !has_content_length_ || content_length_ > 0;
}

std::string HttpHeader::buildHeader(const std::string &method, const std::string &url, const std::string &ver)
{
    processHeader();
    std::string req = method + " " + url + " " + (!ver.empty()?ver:VersionHTTP1_1);
    req += "\r\n";
    for (auto &kv : header_vec_) {
        req += kv.first + ": " + kv.second + "\r\n";
    }
    req += "\r\n";
    return req;
}

std::string HttpHeader::buildHeader(int status_code, const std::string &desc, const std::string &ver, const std::string &req_method)
{
    processHeader(status_code, req_method);
    std::string rsp = (!ver.empty()?ver:VersionHTTP1_1) + " " + std::to_string(status_code);
    if (!desc.empty()) {
        rsp += " " + desc;
    }
    rsp += "\r\n";
    for (auto &kv : header_vec_) {
        rsp += kv.first + ": " + kv.second + "\r\n";
    }
    rsp += "\r\n";
    return rsp;
}

void HttpHeader::reset()
{
    has_content_length_ = false;
    content_length_ = 0;
    is_chunked_ = false;
    has_body_ = false;
    header_vec_.clear();
}

void HttpHeader::setHeaders(const HeaderVector &headers)
{
    for (auto &kv : headers) {
        addHeader(kv.first, kv.second);
    }
}

void HttpHeader::setHeaders(HeaderVector &&headers)
{
    setHeaders(headers);
}

HttpHeader& HttpHeader::operator= (const HttpHeader &other)
{
    if (&other != this) {
        is_chunked_ = other.is_chunked_;
        has_content_length_ = other.has_content_length_;
        content_length_ = other.content_length_;
        has_body_ = other.has_body_;
        header_vec_ = other.header_vec_;
    }
    
    return *this;
}

HttpHeader& HttpHeader::operator= (HttpHeader &&other)
{
    if (&other != this) {
        is_chunked_ = other.is_chunked_;
        has_content_length_ = other.has_content_length_;
        content_length_ = other.content_length_;
        has_body_ = other.has_body_;
        header_vec_ = std::move(other.header_vec_);
    }
    
    return *this;
}
