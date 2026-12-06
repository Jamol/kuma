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

#include "HttpMessage.h"

using namespace kuma;

namespace {

// size of the stack buffer holding a chunk header: 2 hex digits per byte of
// the size plus the trailing CRLF
const size_t CHUNK_HEADER_BUF_SIZE = sizeof(size_t) * 2 + 2;

// writes "<size in hex>CRLF" into buf, returns the number of bytes written.
// This is on the hot path of every chunked send; it used to build a
// std::stringstream for each chunk, which allocates and pulls in the locale.
size_t formatChunkHeader(size_t size, char *buf)
{
    static const char hex_digits[] = "0123456789abcdef";
    char digits[sizeof(size_t) * 2];
    size_t n = 0;
    do {
        digits[n++] = hex_digits[size & 0xf];
        size >>= 4;
    } while (size != 0);
    char *p = buf;
    while (n > 0) {
        *p++ = digits[--n];
    }
    *p++ = '\r';
    *p++ = '\n';
    return size_t(p - buf);
}

} // namespace


int HttpMessage::sendData(const void* data, size_t len)
{
    if(is_chunked_) {
        return sendChunk(data, len);
    }
    if(!data || 0 == len) {
        return 0;
    }
    size_t send_len = len;
    if (has_body_ && hasContentLength() && body_bytes_sent_ + send_len > getContentLength()) {
        send_len = getContentLength() - body_bytes_sent_;
    }
    int ret = sender_(data, send_len);
    if(ret > 0) {
        body_bytes_sent_ += ret;
        if (has_body_ && hasContentLength() && body_bytes_sent_ >= getContentLength()) {
            complete_ = true;
        }
    }
    return ret;
}

int HttpMessage::sendData(const KMBuffer &buf)
{
    if(is_chunked_) {
        return sendChunk(buf);
    }
    auto buf_len = buf.chainLength();
    if(buf_len == 0) {
        return 0;
    }
    
    size_t send_len = buf_len;
    const KMBuffer *send_buf = &buf;
    if (has_body_ && hasContentLength() && body_bytes_sent_ + send_len > getContentLength()) {
        send_len = getContentLength() - body_bytes_sent_;
        send_buf = buf.subbuffer(0, send_len);
    }
    
    int ret = bsender_(*send_buf);
    if (send_buf != &buf) {
        const_cast<KMBuffer*>(send_buf)->destroy();
    }
    if(ret > 0) {
        body_bytes_sent_ += ret;
        if (has_body_ && hasContentLength() && body_bytes_sent_ >= getContentLength()) {
            complete_ = true;
        }
    }
    return ret;
}

int HttpMessage::sendChunk(const void* data, size_t len)
{
    if(nullptr == data || 0 == len) { // chunk end
        static const std::string _chunk_end_token_ = "0\r\n\r\n";
        int ret = sender_(_chunk_end_token_.c_str(), _chunk_end_token_.length());
        if(ret > 0) {
            complete_ = true;
            return 0;
        }
        return ret;
    } else {
        char hdr_buf[CHUNK_HEADER_BUF_SIZE];
        size_t hdr_len = formatChunkHeader(len, hdr_buf);
        iovec iovs[3];
        iovs[0].iov_base = hdr_buf;
        iovs[0].iov_len = static_cast<decltype(iovs[0].iov_len)>(hdr_len);
        iovs[1].iov_base = (char*)data;
        iovs[1].iov_len = static_cast<decltype(iovs[1].iov_len)>(len);
        iovs[2].iov_base = (char*)"\r\n";
        iovs[2].iov_len = 2;
        int ret = vsender_(iovs, 3);
        if(ret > 0) {
            body_bytes_sent_ += len;
            return int(len);
        }
        return ret;
    }
}

int HttpMessage::sendChunk(const KMBuffer &buf)
{
    auto buf_len = buf.chainLength();
    if(buf_len == 0) { // chunk end
        static const std::string _chunk_end_token_ = "0\r\n\r\n";
        int ret = sender_(_chunk_end_token_.c_str(), _chunk_end_token_.length());
        if(ret > 0) {
            complete_ = true;
            return 0;
        }
        return ret;
    } else {
        char hdr_buf[CHUNK_HEADER_BUF_SIZE];
        size_t hdr_len = formatChunkHeader(buf_len, hdr_buf);
        // hdr_buf is not owned by the KMBuffer, bsender_ copies it out before
        // returning (the same lifetime the std::string had here)
        KMBuffer hdr(hdr_buf, hdr_len, hdr_len);
        
        // temporary link to hdr
        hdr.append(const_cast<KMBuffer*>(&buf));
        
        KMBuffer tail("\r\n", 2, 2);
        hdr.append(&tail);
        
        int ret = bsender_(hdr);
        hdr.unlink();
        tail.unlink();
        if(ret > 0) {
            body_bytes_sent_ += buf_len;
            return int(buf_len);
        }
        return ret;
    }
}

void HttpMessage::reset()
{
    HttpHeader::reset();
    body_bytes_sent_ = 0;
    complete_ = false;
}
