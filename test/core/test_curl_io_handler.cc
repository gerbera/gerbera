/*GRB*

    Gerbera - https://gerbera.io/

    test_curl_io_handler.cc - this file is part of Gerbera.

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

#ifdef HAVE_CURL

#include "iohandler/curl_io_handler.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <unistd.h>

// file:// keeps the real curl write path without a network server
class CurlIOHandlerTest : public ::testing::Test {
public:
    static constexpr std::size_t fileSize = 200000;
    static constexpr std::size_t bufSize = CURL_MAX_WRITE_SIZE;

    void SetUp() override
    {
        path = std::filesystem::temp_directory_path() / ("gerbera-curl-io-" + std::to_string(getpid()));
        std::ofstream out(path, std::ios::binary);
        for (std::size_t i = 0; i < fileSize; i++)
            out.put(byteAt(i));
    }

    void TearDown() override
    {
        std::filesystem::remove(path);
    }

    static char byteAt(std::size_t pos) { return static_cast<char>(pos % 251); }

    std::unique_ptr<CurlIOHandler> openHandler()
    {
        auto handler = std::make_unique<CurlIOHandler>(nullptr, "file://" + path.string(), bufSize, 0, std::chrono::seconds(5), std::chrono::seconds(5));
        handler->open(UPNP_READ);
        return handler;
    }

    // reads n bytes and checks they come from file offset pos
    static void expectBytesAt(CurlIOHandler& handler, std::size_t pos, std::size_t n)
    {
        std::array<std::byte, 64> buf {};
        ASSERT_LE(n, buf.size());
        ASSERT_EQ(handler.read(buf.data(), n), static_cast<grb_read_t>(n));
        for (std::size_t i = 0; i < n; i++)
            ASSERT_EQ(static_cast<char>(buf[i]), byteAt(pos + i)) << "at offset " << pos + i;
    }

    std::filesystem::path path;
};

TEST_F(CurlIOHandlerTest, SeekInsideBuffer)
{
    auto handler = openHandler();
    expectBytesAt(*handler, 0, 50);
    handler->seek(100, SEEK_SET);
    expectBytesAt(*handler, 100, 50);
    handler->close();
}

TEST_F(CurlIOHandlerTest, SeekBackwardRefetches)
{
    auto handler = openHandler();
    expectBytesAt(*handler, 0, 50);
    handler->seek(10, SEEK_SET);
    expectBytesAt(*handler, 10, 50);
    handler->close();
}

// gerbera#4096: an offset that does not fit in int wrapped the ring buffer index
TEST_F(CurlIOHandlerTest, SeekBeyond32BitDoesNotUseBuffer)
{
    auto handler = openHandler();
    expectBytesAt(*handler, 0, 50);
    handler->seek(3000000000LL, SEEK_SET);
    std::array<std::byte, 64> buf {};
    EXPECT_LE(handler->read(buf.data(), buf.size()), 0);
    handler->close();
}

#endif // HAVE_CURL
