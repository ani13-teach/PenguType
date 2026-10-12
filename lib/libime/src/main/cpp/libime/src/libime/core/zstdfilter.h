/*
 * SPDX-FileCopyrightText: 2023-2023 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef LIBIME_ZSTDFILTER_H
#define LIBIME_ZSTDFILTER_H

#include <cstddef>
#include <cstring>
#include <ios>
#include <istream>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <boost/iostreams/categories.hpp>
#include <boost/iostreams/constants.hpp>
#include <boost/iostreams/filter/symmetric.hpp>
#include <boost/iostreams/filtering_streambuf.hpp>
#include <boost/iostreams/pipeline.hpp>
#include <boost/throw_exception.hpp>
#include <fcitx-utils/log.h>
#include <fcitx-utils/misc.h>
#include <zstd.h>

namespace libime {

class ZSTDError : public std::ios::failure {
public:
    explicit ZSTDError(size_t error)
        : std::ios::failure(ZSTD_getErrorName(error)), error_(error) {}

    size_t error() const { return error_; }
    static void check(size_t error) {
        if (ZSTD_isError(error)) {
            boost::throw_exception(ZSTDError(error));
        }
    }

private:
    size_t error_;
};

namespace details {

// Boost's ostream adapter writes directly to rdbuf(), which does not set the
// owning ostream's failure flags on a short write. Use checked writes so a
// footer failure cannot be lost while the filter chain is being closed.
struct CheckedOStreamSink {
    using char_type = char;
    struct category : boost::iostreams::sink_tag,
                      boost::iostreams::flushable_tag {};
    std::ostream *stream;

    std::streamsize write(const char *data, std::streamsize size) {
        stream->write(data, size);
        if (!*stream) {
            throw std::ios_base::failure("Failed to write compressed data");
        }
        return size;
    }
    bool flush() {
        stream->flush();
        if (!*stream) {
            throw std::ios_base::failure("Failed to flush compressed data");
        }
        return true;
    }
};

enum class ZSTDResult {
    StreamEnd,
    Okay,
};

class ZSTDFilterBase {
public:
    using char_type = char;
    ZSTDFilterBase(const ZSTDFilterBase &) = delete;

protected:
    ZSTDFilterBase() = default;
    ~ZSTDFilterBase() {}
    void before(const char *&src_begin, const char *src_end, char *&dest_begin,
                const char *dest_end) {
        in_.src = src_begin;
        in_.size = static_cast<size_t>(src_end - src_begin);
        in_.pos = 0;
        out_.dst = dest_begin;
        out_.size = static_cast<size_t>(dest_end - dest_begin);
        out_.pos = 0;
    }
    void after(const char *&src_begin, char *&dest_begin,
               bool /*unused*/) const {
        src_begin = reinterpret_cast<const char *>(in_.src) + in_.pos;
        dest_begin = reinterpret_cast<char *>(out_.dst) + out_.pos;
    }
    void reset() {
        memset(&in_, 0, sizeof(in_));
        memset(&out_, 0, sizeof(out_));
        eof_ = 0;
    }

    ZSTD_inBuffer in_;
    ZSTD_outBuffer out_;
    int eof_ = 0;
};

class ZSTDCompressorImpl : public ZSTDFilterBase {
public:
    ZSTDCompressorImpl() : cstream_(ZSTD_createCStream()) { reset(); }
    bool filter(const char *&src_begin, const char *src_end, char *&dest_begin,
                char *dest_end, bool flush) {
        before(src_begin, src_end, dest_begin, dest_end);
        auto result = deflate(flush);
        after(src_begin, dest_begin, true);
        return result != ZSTDResult::StreamEnd;
    }
    void close() { reset(); }

private:
    void reset() {
        ZSTDFilterBase::reset();
        ZSTDError::check(ZSTD_initCStream(cstream_.get(), 0));
        // Enable checksum.
        ZSTDError::check(
            ZSTD_CCtx_setParameter(cstream_.get(), ZSTD_c_checksumFlag, 1));
    }

    ZSTDResult deflate(bool finish) {
        // Ignore spurious extra calls.
        // Note size > 0 will trigger an error in this case.
        if (eof_ && in_.size == 0) {
            return ZSTDResult::StreamEnd;
        }
        size_t result = ZSTD_compressStream(cstream_.get(), &out_, &in_);
        ZSTDError::check(result);
        if (finish) {
            result = ZSTD_endStream(cstream_.get(), &out_);
            ZSTDError::check(result);
            eof_ = result == 0;
            return eof_ ? ZSTDResult::StreamEnd : ZSTDResult::Okay;
        }
        return ZSTDResult::Okay;
    }

    fcitx::UniqueCPtr<ZSTD_CStream, &ZSTD_freeCStream> cstream_;
};

class ZSTDDecompressorImpl : public ZSTDFilterBase {
public:
    explicit ZSTDDecompressorImpl(
        size_t maxOutputBytes = std::numeric_limits<size_t>::max())
        : dstream_(ZSTD_createDStream()), maxOutputBytes_(maxOutputBytes) {
        reset();
    }
    bool filter(const char *&src_begin, const char *src_end, char *&dest_begin,
                char *dest_end, bool flush) {
        before(src_begin, src_end, dest_begin, dest_end);
        auto result = inflate(flush);
        after(src_begin, dest_begin, false);
        return result != ZSTDResult::StreamEnd;
    }
    void close() { reset(); }

private:
    void reset() {
        ZSTDFilterBase::reset();
        ZSTDError::check(ZSTD_initDStream(dstream_.get()));
        outputBytes_ = 0;
        hasInput_ = false;
        frameComplete_ = false;
        if (maxOutputBytes_ != std::numeric_limits<size_t>::max()) {
            // Keep the default compressor's 2 MiB streaming window usable,
            // but never allow a finite-budget decoder more than 64 MiB.
            int windowLog = 21;
            while (windowLog < 26 &&
                   (size_t{1} << windowLog) < maxOutputBytes_) {
                ++windowLog;
            }
            ZSTDError::check(ZSTD_DCtx_setParameter(
                dstream_.get(), ZSTD_d_windowLogMax, windowLog));
        }
    }

    ZSTDResult inflate(bool finish) {
        // Do not start an empty next frame after completing the last one.
        if (in_.size == 0 && frameComplete_) {
            return finish ? ZSTDResult::StreamEnd : ZSTDResult::Okay;
        }
        hasInput_ = hasInput_ || in_.size != 0;
        // need loop since iostream code cannot handle short reads
        do {
            const size_t previousOutput = out_.pos;
            size_t result = ZSTD_decompressStream(dstream_.get(), &out_, &in_);
            const size_t produced = out_.pos - previousOutput;
            // Subtract first so even a size_t-sized budget cannot overflow.
            if (produced > maxOutputBytes_ - outputBytes_) {
                throw std::invalid_argument("ZSTD output exceeds size limit");
            }
            outputBytes_ += produced;
            ZSTDError::check(result);
            frameComplete_ = result == 0;
        } while (in_.pos < in_.size && out_.pos < out_.size);
        if (finish && in_.size == 0 && out_.pos == 0) {
            if (hasInput_ && !frameComplete_) {
                throw std::invalid_argument("Truncated ZSTD frame");
            }
            return ZSTDResult::StreamEnd;
        }
        return ZSTDResult::Okay;
    }

    fcitx::UniqueCPtr<ZSTD_DStream, &ZSTD_freeDStream> dstream_;
    const size_t maxOutputBytes_;
    size_t outputBytes_ = 0;
    bool hasInput_ = false;
    bool frameComplete_ = false;
};

} // namespace details

struct ZSTDCompressor
    : boost::iostreams::symmetric_filter<details::ZSTDCompressorImpl> {
private:
    using impl_type = details::ZSTDCompressorImpl;
    using base_type = symmetric_filter<impl_type>;

public:
    using char_type = typename base_type::char_type;
    using category = typename base_type::category;
    ZSTDCompressor(std::streamsize buffer_size =
                       boost::iostreams::default_device_buffer_size)
        : base_type(buffer_size) {}
};
BOOST_IOSTREAMS_PIPABLE(ZSTDCompressor, 0)

struct ZSTDDecompressor
    : boost::iostreams::symmetric_filter<details::ZSTDDecompressorImpl> {
private:
    using impl_type = details::ZSTDDecompressorImpl;
    using base_type = symmetric_filter<impl_type>;

public:
    using char_type = typename base_type::char_type;
    using category = typename base_type::category;
    ZSTDDecompressor(std::streamsize buffer_size =
                         boost::iostreams::default_device_buffer_size,
                     size_t maxOutputBytes = std::numeric_limits<size_t>::max())
        : base_type(buffer_size, maxOutputBytes) {}
};
BOOST_IOSTREAMS_PIPABLE(ZSTDDecompressor, 0)

template <typename Callback>
inline void
readZSTDCompressed(std::istream &in, const Callback &callback,
                   size_t maxOutputBytes = std::numeric_limits<size_t>::max()) {
    boost::iostreams::filtering_istreambuf compressBuf;
    compressBuf.push(ZSTDDecompressor(
        boost::iostreams::default_device_buffer_size, maxOutputBytes));
    compressBuf.push(in);
    std::istream compressIn(&compressBuf);
    // Stream reads may otherwise swallow filter exceptions into badbit.
    compressIn.exceptions(std::ios::badbit);
    callback(compressIn);
    if (compressIn.bad()) {
        throw std::invalid_argument("Failed to load dict data");
    }
    // Validate every footer (including concatenated frames), even if the
    // callback stopped early or left failbit/eofbit set. Discard in chunks;
    // never allocate storage proportional to the decompressed size.
    compressIn.clear();
    compressIn.exceptions(std::ios::badbit);
    char remaining[4096];
    while (compressIn.read(remaining, sizeof(remaining))) {
    }
    if (compressIn.bad()) {
        throw std::invalid_argument("Failed to load dict data");
    }
}

template <typename Callback>
inline void writeZSTDCompressed(std::ostream &out, const Callback &callback) {
    boost::iostreams::filtering_streambuf<boost::iostreams::output> compressBuf;
    compressBuf.push(ZSTDCompressor());
    compressBuf.push(details::CheckedOStreamSink{&out});
    std::ostream compressOut(&compressBuf);
    compressOut.exceptions(std::ios::badbit | std::ios::failbit);
    callback(compressOut);
    // Close explicitly: the destructor cannot report a failed final frame
    // write. A disk-full error during footer output must not look successful.
    compressOut.flush();
    compressBuf.reset();
    if (!out) {
        throw std::ios_base::failure("Failed to save compressed data");
    }
}

} // namespace libime

#endif
