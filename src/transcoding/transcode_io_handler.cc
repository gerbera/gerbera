/*GRB*

    Gerbera - https://gerbera.io/

    transcode_io_handler.cc - this file is part of Gerbera.

    Copyright (C) 2026 Gerbera Contributors

    Gerbera is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 2
    as published by the Free Software Foundation.

    Gerbera is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Gerbera.  If not, see <http://www.gnu.org/licenses/>.

    $Id$
*/

// Based in https://github.com/FFmpeg/FFmpeg/blob/master/doc/examples/transcode.c

/*
 * Copyright (c) 2010 Nicolas George
 * Copyright (c) 2011 Stefano Sabatini
 * Copyright (c) 2014 Andrey Utkin
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

/// @file transcoding/transcode_io_handler.cc
#define GRB_LOG_FAC GrbLogFacility::transcoding

#include "transcode_io_handler.h"

#ifdef HAVE_FFMPEG

#include "config/result/transcoding.h"
#include "exceptions.h"
#include "metadata/metadata_enums.h"
#include "transcoding/transcode_int_util.h"
#include "upnp/compat.h"
#include "util/logger.h"
#include "util/tools.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/parseutils.h>
}

#include "util/ffmpeg_compat.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

#define TRANSCODE_OPEN_ERROR "Opening {} failed: {}"

TranscodeInternalIOHandler::TranscodeInternalIOHandler(
    const fs::path& filename,
    fs::path tempPath,
    std::shared_ptr<TranscodingProfile> profile,
    std::shared_ptr<CdsObject> obj,
    off_t offset)
    : file(filename)
    , tmpDir(std::move(tempPath))
    , profile(std::move(profile))
    , obj(std::move(obj))
    , offset(offset)
{
    log_debug("path = {}", file.getPath().string());
}

TranscodeInternalIOHandler::~TranscodeInternalIOHandler()
{
    log_debug("cleanup");
    av_packet_free(&packet);
    avformat_close_input(&inFormatContext);
    if (fileOutput && outFormatContext && outFormatContext->pb)
        avio_closep(&outFormatContext->pb);
    else if (outFormatContext && outFormatContext->pb) {
        uint8_t* buffer = nullptr;
        int size = avio_close_dyn_buf(outFormatContext->pb, &buffer);
        if (size < 0)
            log_error("Close dyn buffer failed (error '{}')", av_err2str(size));
        av_free(buffer);
        outFormatContext->pb = nullptr;
    }
    avformat_free_context(outFormatContext);
}

void TranscodeInternalIOHandler::open(UpnpOpenFileMode_t mode)
{
    log_debug("open {}", file.getPath().string());
    if (mode != UPNP_READ)
        throw_std_runtime_error("UpnpOpenFileMode {} not supported", mode);

    std::lock_guard<std::mutex> lock(mutex);
    auto path = tmpDir / fmt::format("grb-tr-{}.{}", generateRandomId(), profile->encoder.getFormat());
    int ret = init(path);
    if (ret < 0)
        throw_std_runtime_error(TRANSCODE_OPEN_ERROR, file.getPath().string(), av_err2str(ret));
}

WavHeader TranscodeInternalIOHandler::openWav(off_t startSample)
{
    if (!profile->isSeekableSoundtrack() || profile->encoder.getFormat() != CONTENT_TYPE_WAV || startSample < 0 || offset != 0)
        throw_std_runtime_error("Invalid WAV request");
    // A non-seekable WAV muxer leaves both lengths unknown. Keep its header
    // (including the speaker mask) and supply the sizes without reading PCM.
    int ret = init("soundtrack.wav", startSample);
    if (ret < 0)
        throw_std_runtime_error(TRANSCODE_OPEN_ERROR, file.getPath().string(), av_err2str(ret));

    const auto stream = inFormatContext->streams[*audioStream];
    const auto pcm = as_codecpar(outFormatContext->streams[0]);
    const AVRational samples { 1, pcm->sample_rate };
    std::int64_t frames;
    if (stream->duration > 0) {
        frames = av_rescale_q(stream->duration, stream->time_base, samples);
    } else {
        // Matroska often stores the individual track length only in a tag.
        // Another stream may extend past the end of the selected audio.
        auto duration = inFormatContext->duration;
        if (const auto tag = av_dict_get(stream->metadata, "DURATION", nullptr, 0)) {
            std::int64_t tagged = 0;
            if (av_parse_time(&tagged, tag->value, 1) == 0 && tagged > 0)
                duration = tagged;
        }
        frames = av_rescale_q(duration, AV_TIME_BASE_Q, samples);
        // Keep the entire last AC-3 frame even if the declared running time
        // ends between frame boundaries.
        const auto decoder = streamCtx.at(*audioStream)->getDecoder();
        if (decoder->codec_id == AV_CODEC_ID_AC3 && duration > 0) {
            const AVRational block { av_get_audio_frame_duration(decoder, 0), decoder->sample_rate };
            if (block.num > 0)
                frames = av_rescale_q(av_rescale_q_rnd(duration, AV_TIME_BASE_Q, block, AV_ROUND_UP), block, samples);
        }
    }

    WavHeader result;
    result.bytes = readBuffer();
    result.blockAlign = pcm->block_align;
    const auto length = result.bytes.size();
    if (length < 44 || std::memcmp(result.bytes.data(), RIFF_MAGIC, 4)
        || std::memcmp(result.bytes.data() + length - 8, RIFF_DATA_CHUNK, 4)
        || result.blockAlign <= 0 || frames <= 0)
        throw_std_runtime_error("Cannot determine WAV layout for {}", file.getPath().string());

    // A RIFF chunk has a 32-bit length. Include the optional word-alignment
    // byte in the file length only, never in the data chunk or sample count.
    constexpr auto maxSize = std::min<std::int64_t>(UINT32_MAX, std::numeric_limits<off_t>::max());
    if (frames > (maxSize - static_cast<off_t>(length) - 1) / result.blockAlign)
        throw_std_runtime_error("Soundtrack exceeds the WAV size limit for {}", file.getPath().string());
    result.dataSize = frames * result.blockAlign;
    AV_WL32(result.bytes.data() + 4, length - 8 + result.dataSize + (result.dataSize & 1));
    AV_WL32(result.bytes.data() + length - 4, result.dataSize);
    return result;
}

int TranscodeInternalIOHandler::init(const std::string& filename, off_t startSample)
{
    int ret = open_input_file();
    if (ret < 0)
        return ret;
    ret = open_output_file(filename);
    if (ret < 0)
        return ret;

    // https://www.ffmpeg.org/doxygen/8.0/group__lavf__decoding.html#ga3b40fc8d2fda6992ae6ea2567d71ba30
    // int avformat_seek_file(AVFormatContext* s, int stream_index, int64_t min_ts, int64_t ts, int64_t max_ts, int flags)
    if (offset > 0) {
        ret = avformat_seek_file(inFormatContext, -1, offset, offset, offset, AVSEEK_FLAG_BYTE);
        if (ret < 0)
            return ret;
    }
    ret = init_filters(startSample);
    if (ret < 0)
        return ret;
    packet = av_packet_alloc();
    return packet ? 0 : AVERROR(ENOMEM);
}

grb_read_t TranscodeInternalIOHandler::read(std::byte* buf, std::size_t length)
{
    std::lock_guard<std::mutex> lock(mutex);
    log_debug("read {} {}", file.getPath().string(), length);

    std::size_t written = 0;
    while (written < length) {
        if (bufferOffset == extraData.size()) {
            if (isEOF)
                break;
            auto ret = filterPacket();
            if (ret == AVERROR_EOF || (!audioStream && ret == AVERROR(EAGAIN))) {
                ret = closeOutput();
                isEOF = true;
            }
            if (ret < 0) {
                log_error("Transcoding failed: {}", av_err2str(ret));
                return GRB_READ_ERROR;
            }
            if (audioStream && !isEOF && avio_tell(outFormatContext->pb) == 0)
                continue;
            extraData = readBuffer();
            bufferOffset = 0;
        }
        auto count = std::min(length - written, extraData.size() - bufferOffset);
        if (count) {
            std::memcpy(buf + written, extraData.data() + bufferOffset, count);
            bufferOffset += count;
            written += count;
        }
    }
    outputPosition += written;
    return grb_read_t(written);
}

void TranscodeInternalIOHandler::seek(off_t offset, int whence)
{
    std::lock_guard<std::mutex> lock(mutex);

    if (!inFormatContext || !inFormatContext->pb)
        return;

    // Output byte offsets never correspond to offsets in the movie.
    if (audioStream) {
        if (offset == 0 && whence == SEEK_SET && !outputPosition)
            return;
        throw_std_runtime_error("Audio extraction is sequential");
    }

    // https://www.ffmpeg.org/doxygen/8.0/avio_8h.html#a03e23bf0144030961c34e803c71f614f
    if (avio_seek(inFormatContext->pb, offset, whence) < 0) {
        throw_std_runtime_error("avio_seek failed");
    }
    extraData.clear();
    bufferOffset = 0;
}

off_t TranscodeInternalIOHandler::tell()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (audioStream)
        return outputPosition;
    if (inFormatContext && inFormatContext->pb)
        return avio_tell(inFormatContext->pb);
    return -1;
}

void TranscodeInternalIOHandler::close()
{
}

int TranscodeInternalIOHandler::open_input_file()
{
    inFormatContext = nullptr;
    log_debug("start '{}'", file.getPath().c_str());
    int ret = avformat_open_input(&inFormatContext, file.getPath().c_str(), nullptr, nullptr);
    if (ret < 0) {
        log_error("Cannot open input file {} (error '{}')", file.getPath().c_str(), av_err2str(ret));
        return ret;
    }

    ret = avformat_find_stream_info(inFormatContext, nullptr);
    if (ret < 0) {
        log_error("Cannot find stream information in {} (error '{}')", file.getPath().c_str(), av_err2str(ret));
        return ret;
    }

    // Match the first usable audio stream recorded by FfmpegHandler on the
    // main resource. Never open a video decoder for an audio-only profile.
    for (std::size_t streamNumber = 0; streamNumber < inFormatContext->nb_streams; streamNumber++) {
        auto stream = inFormatContext->streams[streamNumber];
        if (profile->isSoundtrack()) {
            auto params = as_codecpar(stream);
            if (audioStream || params->codec_type != AVMEDIA_TYPE_AUDIO || params->sample_rate <= 0) {
                stream->discard = AVDISCARD_ALL;
                continue;
            }
            audioStream = streamNumber;
            if (profile->encoder.getFormat() == CONTENT_TYPE_FLAC && params->codec_id == AV_CODEC_ID_FLAC
                && profile->encoder.getACodec() == CONTENT_TYPE_FLAC && profile->encoder.getAFilter().empty()
                && profile->getSampleFreq() == SOURCE && profile->getNumChannels() == SOURCE)
                continue; // Remux compatible FLAC packets without decoding or encoding.
        }
        auto sCtx = std::make_shared<StreamContext>(stream, streamNumber, inFormatContext, profile);
        if (!*sCtx) {
            log_error("Cannot create context for #{}", streamNumber);
            return AVERROR_UNKNOWN;
        }
        streamCtx.emplace(streamNumber, std::move(sCtx));
    }

    if (profile->isSoundtrack() && !audioStream)
        return AVERROR_STREAM_NOT_FOUND;

    av_dump_format(inFormatContext, 0, file.getPath().c_str(), 0);
    log_debug("end '{}'", file.getPath().c_str());
    return ret;
}

int TranscodeInternalIOHandler::open_output_file(const std::string& filename)
{
    int ret;

    log_debug("start '{}'", filename);
    outFormatContext = nullptr;
    if (filename.empty())
        ret = avformat_alloc_output_context2(&outFormatContext, nullptr, profile->encoder.getFormat().c_str(), nullptr);
    else
        ret = avformat_alloc_output_context2(&outFormatContext, nullptr, profile->encoder.getFormat().c_str(), filename.c_str());
    if (ret < 0) {
        log_error("Could not create output context for '{}' (error '{}')", filename, av_err2str(ret));
        return ret;
    }

    for (std::size_t streamNumber = 0; streamNumber < inFormatContext->nb_streams; streamNumber++) {
        if (audioStream && streamNumber != *audioStream)
            continue;
        AVStream* out_stream = avformat_new_stream(outFormatContext, nullptr);
        if (!out_stream) {
            log_error("Failed allocating output stream #{}", streamNumber);
            return AVERROR_UNKNOWN;
        }
        if (audioStream && streamCtx.empty()) {
            auto input = inFormatContext->streams[streamNumber];
            ret = avcodec_parameters_copy(as_codecpar(out_stream), as_codecpar(input));
            as_codecpar(out_stream)->codec_tag = 0;
            out_stream->time_base = input->time_base;
        } else {
            ret = streamCtx.at(streamNumber)->createEncoder(out_stream, outFormatContext);
        }
        if (ret < 0) {
            log_error("Could not create output encoder for '{}'", filename);
            return ret;
        }
    }
    if (!filename.empty()) {
        av_dump_format(outFormatContext, 0, filename.c_str(), 1);

        if (fileOutput)
            ret = avio_open(&outFormatContext->pb, filename.c_str(), AVIO_FLAG_WRITE);
        else if (!(outFormatContext->oformat->flags & AVFMT_NOFILE)) {
            ret = avio_open_dyn_buf(&outFormatContext->pb);
            if (ret >= 0)
                outFormatContext->pb->seekable = 0;
        }
        if (ret < 0) {
            log_error("Could not open output file '{}' (error '{}')", filename, av_err2str(ret));
            return ret;
        }

        AVDictionary* muxOpts = nullptr;
        const auto& muxOptStr = profile->encoder.getMuxOpts();
        if (!muxOptStr.empty()) {
            ret = av_dict_parse_string(&muxOpts, muxOptStr.c_str(), "=", ":", 0);
            if (ret < 0) {
                log_error("Invalid muxopts '{}' (error '{}')", muxOptStr, av_err2str(ret));
                av_dict_free(&muxOpts);
                return ret;
            }
        }

        /* init muxer, write output file header */
        ret = avformat_write_header(outFormatContext, &muxOpts);

        const AVDictionaryEntry* e = nullptr;
        while ((e = av_dict_get(muxOpts, "", e, AV_DICT_IGNORE_SUFFIX)))
            log_warning("Unused muxer option '{}={}'", e->key, e->value);
        av_dict_free(&muxOpts);

        if (ret < 0) {
            log_error("Error occurred when opening output file '{}' (error '{}')", filename, av_err2str(ret));
            return ret;
        }
    } else {
        ret = avformat_init_output(outFormatContext, nullptr);
        if (ret < 0) {
            log_error("Could not open output stream (error '{}')", av_err2str(ret));
            return ret;
        }
    }

    return ret;
}

int TranscodeInternalIOHandler::init_filters(off_t startSample)
{
    log_debug("start");
    for (const auto& [i, stream] : streamCtx) {
        if (!(as_codecpar(inFormatContext->streams[i])->codec_type == AVMEDIA_TYPE_AUDIO
                || as_codecpar(inFormatContext->streams[i])->codec_type == AVMEDIA_TYPE_VIDEO))
            continue;

        std::string filter_spec;
        if (as_codecpar(inFormatContext->streams[i])->codec_type == AVMEDIA_TYPE_VIDEO) {
            filter_spec = (!profile->encoder.getVFilter().empty())
                ? profile->encoder.getVFilter()
                : "null"; /* passthrough (dummy) filter for video */
        } else {
            filter_spec = (!profile->encoder.getAFilter().empty())
                ? profile->encoder.getAFilter()
                : "anull"; /* passthrough (dummy) filter for audio */
            // Trimming decoded samples keeps arbitrary byte ranges identical
            // even with coarse timestamps, codec priming or AC-3 dither state.
            if (startSample > 0)
                filter_spec = fmt::format("aformat=sample_rates={},atrim=start_sample={},asetpts=N/SR/TB", stream->getEncoder()->sample_rate, startSample);
        }

        auto fCtx = std::make_shared<FilteringContext>(stream->getDecoder(), stream->getEncoder(), audioStream ? 0 : i, filter_spec, profile);
        if (!*fCtx)
            return AVERROR_INVALIDDATA;
        filteringCtx.emplace(i, std::move(fCtx));
    }
    log_debug("end");
    return 0;
}

int TranscodeInternalIOHandler::flush_encoder(std::size_t stream_index)
{
    if (!(streamCtx.at(stream_index)->getEncoder()->codec->capabilities & AV_CODEC_CAP_DELAY))
        return 0;

    log_debug("Flushing stream #{} encoder", stream_index);
    return filteringCtx.at(stream_index)->encodeWriteFrame(outFormatContext, true);
}

int TranscodeInternalIOHandler::filterPacket()
{
    int ret = av_read_frame(inFormatContext, packet);
    if (ret < 0) {
        log_debug("(error '{}')", av_err2str(ret));
        return audioStream ? ret : AVERROR(EAGAIN);
    }
    std::size_t stream_index = packet->stream_index;
    log_debug("Demuxer gave frame of stream_index #{}", stream_index);
    if (audioStream && stream_index != *audioStream) {
        av_packet_unref(packet);
        return 0;
    }
    auto it = filteringCtx.find(stream_index);
    if (it != filteringCtx.end()) {
        const auto& filter = it->second;
        auto stream = streamCtx.at(stream_index);

        log_debug("Going to reencode&filter the frame");

        ret = stream->sendPacket(packet);
        if (ret < 0) {
            log_error("Decoding failed (error '{}')", av_err2str(ret));
            return audioStream ? ret : AVERROR(EAGAIN);
        }

        while (ret >= 0) {
            ret = stream->receiveFrame();
            if (ret == AVERROR_EOF || ret == AVERROR(EAGAIN))
                break;
            else if (ret < 0)
                return ret;

            stream->dec_frame->pts = stream->dec_frame->best_effort_timestamp;
            ret = filter->filterEncodeWriteFrame(stream->dec_frame, outFormatContext);
            if (ret < 0)
                return ret;
        }
    } else {
        /* remux this frame without reencoding */
        if (audioStream)
            packet->stream_index = 0;
        av_packet_rescale_ts(packet,
            inFormatContext->streams[stream_index]->time_base,
            outFormatContext->streams[packet->stream_index]->time_base);

        ret = av_interleaved_write_frame(outFormatContext, packet);
        if (ret < 0) {
            log_debug("Flushing av_interleaved_write_frame (error '{}')", av_err2str(ret));
            return ret;
        }
    }
    av_packet_unref(packet);
    return 0;
}

int TranscodeInternalIOHandler::run(const std::string& outputFileName)
{
    fileOutput = true;
    int ret = init(outputFileName);
    if (ret < 0)
        return ret;
    do {
        ret = filterPacket();
    } while (ret >= 0);
    if (ret != AVERROR_EOF && (audioStream || ret != AVERROR(EAGAIN)))
        return ret;

    ret = closeOutput();
    int status = avio_closep(&outFormatContext->pb);
    return ret < 0 ? ret : status;
}

int TranscodeInternalIOHandler::closeOutput()
{
    int ret = 0;
    /* flush decoders, filters and encoders */
    for (const auto& [i, filter] : filteringCtx) {
        auto inputContext = streamCtx.at(i);

        log_debug("Flushing stream #{} decoder", i);

        /* flush decoder */
        ret = inputContext->sendPacket(nullptr);
        if (ret < 0) {
            log_error("Flushing decoding failed (error '{}')", av_err2str(ret));
            return ret;
        }

        while (ret >= 0) {
            ret = inputContext->receiveFrame();
            if (ret == AVERROR_EOF)
                break;
            else if (ret < 0)
                return ret;

            inputContext->dec_frame->pts = inputContext->dec_frame->best_effort_timestamp;
            ret = filter->filterEncodeWriteFrame(inputContext->dec_frame, outFormatContext);
            if (ret < 0)
                return ret;
        }

        /* flush filter */
        ret = filter->filterEncodeWriteFrame(nullptr, outFormatContext);
        if (ret < 0) {
            log_error("Flushing filter failed (error '{}')", av_err2str(ret));
            return ret;
        }

        /* flush encoder */
        ret = flush_encoder(i);
        if (ret < 0) {
            log_error("Flushing encoder failed (error '{}')", av_err2str(ret));
            return ret;
        }
    }

    return av_write_trailer(outFormatContext);
}

std::vector<std::byte> TranscodeInternalIOHandler::readBuffer()
{
    uint8_t* buffer = nullptr;
    std::vector<std::byte> result;
    log_debug("Fetching Result from buffer");

    if (!outFormatContext || !outFormatContext->pb)
        return result;

    int size = avio_close_dyn_buf(outFormatContext->pb, &buffer);
    outFormatContext->pb = nullptr;
    if (size >= 0) {
        if (size > 0)
            result = std::vector<std::byte>((std::byte*)buffer, (std::byte*)(buffer + size));
        log_debug("Got {} bytes from buffer", size);
    } else {
        log_error("Close dyn buffer failed (error '{}')", av_err2str(size));
    }
    av_free(buffer);

    int ret = avio_open_dyn_buf(&outFormatContext->pb);
    if (ret < 0)
        log_error("Open dyn buffer failed (error '{}')", av_err2str(ret));
    else
        outFormatContext->pb->seekable = 0;
    return result;
}

#endif
