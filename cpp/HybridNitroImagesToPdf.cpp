#include "HybridNitroImagesToPdf.hpp"
#include <fstream>
#include <sstream>
#include <vector>
#include <cstring>
#include <stdexcept>
#include <zlib.h>

namespace margelo::nitro::nitroimagestopdf {

namespace {

bool isJpegFile(const std::vector<uint8_t>& data) {
    return data.size() >= 2 && data[0] == 0xFF && data[1] == 0xD8;
}

bool isPngFile(const std::vector<uint8_t>& data) {
    return data.size() >= 8 &&
           data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47 &&
           data[4] == 0x0D && data[5] == 0x0A && data[6] == 0x1A && data[7] == 0x0A;
}

uint16_t readU16BE(const uint8_t* p) {
    return (uint16_t(p[0]) << 8) | uint16_t(p[1]);
}

uint32_t readU32BE(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

bool getJpegDimensions(const std::vector<uint8_t>& data, int& width, int& height) {
    size_t i = 2;
    while (i < data.size() - 1) {
        if (data[i] != 0xFF) return false;
        uint8_t marker = data[i + 1];
        if (marker == 0xC0 || marker == 0xC2) {
            if (i + 9 >= data.size()) return false;
            height = readU16BE(&data[i + 5]);
            width = readU16BE(&data[i + 7]);
            return true;
        }
        if (marker == 0xD9 || marker == 0xDA) return false;
        if (i + 3 >= data.size()) return false;
        uint16_t len = readU16BE(&data[i + 2]);
        i += 2 + len;
    }
    return false;
}

// Decode PNG to raw RGB pixels
std::vector<uint8_t> decodePngToRGB(const std::vector<uint8_t>& pngData, int& width, int& height) {
    if (pngData.size() < 29) throw std::runtime_error("PNG too small");

    // Parse IHDR (at offset 8: 4 len + 4 type + 13 data)
    width = (int)readU32BE(&pngData[16]);
    height = (int)readU32BE(&pngData[20]);
    uint8_t bitDepth = pngData[24];
    uint8_t colorType = pngData[25];

    if (bitDepth != 8) throw std::runtime_error("Only 8-bit PNG supported");

    int channels;
    switch (colorType) {
        case 2: channels = 3; break; // RGB
        case 6: channels = 4; break; // RGBA
        case 0: channels = 1; break; // Grayscale
        case 4: channels = 2; break; // Grayscale+Alpha
        default: throw std::runtime_error("Unsupported PNG color type");
    }

    // Collect all IDAT chunks
    std::vector<uint8_t> compressedData;
    size_t offset = 8; // skip PNG signature
    while (offset + 12 <= pngData.size()) {
        uint32_t chunkLen = readU32BE(&pngData[offset]);
        std::string chunkType(reinterpret_cast<const char*>(&pngData[offset + 4]), 4);
        if (chunkType == "IDAT") {
            compressedData.insert(compressedData.end(),
                                  &pngData[offset + 8],
                                  &pngData[offset + 8 + chunkLen]);
        } else if (chunkType == "IEND") {
            break;
        }
        offset += 12 + chunkLen; // 4 len + 4 type + data + 4 crc
    }

    // Decompress with zlib
    size_t stride = 1 + width * channels; // 1 filter byte per row
    size_t rawSize = stride * height;
    std::vector<uint8_t> rawData(rawSize);

    z_stream strm = {};
    if (inflateInit(&strm) != Z_OK) throw std::runtime_error("zlib init failed");
    strm.next_in = compressedData.data();
    strm.avail_in = (uInt)compressedData.size();
    strm.next_out = rawData.data();
    strm.avail_out = (uInt)rawSize;

    int ret = inflate(&strm, Z_FINISH);
    inflateEnd(&strm);
    if (ret != Z_STREAM_END) throw std::runtime_error("PNG decompression failed");

    // Un-filter and convert to RGB
    std::vector<uint8_t> rgb(width * height * 3);
    int bpp = channels; // bytes per pixel

    auto paethPredictor = [](int a, int b, int c) -> uint8_t {
        int p = a + b - c;
        int pa = std::abs(p - a);
        int pb = std::abs(p - b);
        int pc = std::abs(p - c);
        if (pa <= pb && pa <= pc) return (uint8_t)a;
        if (pb <= pc) return (uint8_t)b;
        return (uint8_t)c;
    };

    std::vector<uint8_t> prevRow(width * channels, 0);
    std::vector<uint8_t> curRow(width * channels);

    for (int y = 0; y < height; y++) {
        size_t rowOffset = y * stride;
        uint8_t filter = rawData[rowOffset];
        const uint8_t* src = &rawData[rowOffset + 1];

        for (int x = 0; x < width * channels; x++) {
            uint8_t raw = src[x];
            uint8_t a = (x >= bpp) ? curRow[x - bpp] : 0;
            uint8_t b = prevRow[x];
            uint8_t c = (x >= bpp) ? prevRow[x - bpp] : 0;

            switch (filter) {
                case 0: curRow[x] = raw; break;
                case 1: curRow[x] = raw + a; break;
                case 2: curRow[x] = raw + b; break;
                case 3: curRow[x] = raw + (uint8_t)((a + b) / 2); break;
                case 4: curRow[x] = raw + paethPredictor(a, b, c); break;
                default: curRow[x] = raw; break;
            }
        }

        // Convert to RGB
        for (int x = 0; x < width; x++) {
            int dstIdx = (y * width + x) * 3;
            switch (colorType) {
                case 2: // RGB
                    rgb[dstIdx]     = curRow[x * 3];
                    rgb[dstIdx + 1] = curRow[x * 3 + 1];
                    rgb[dstIdx + 2] = curRow[x * 3 + 2];
                    break;
                case 6: // RGBA - drop alpha
                    rgb[dstIdx]     = curRow[x * 4];
                    rgb[dstIdx + 1] = curRow[x * 4 + 1];
                    rgb[dstIdx + 2] = curRow[x * 4 + 2];
                    break;
                case 0: // Grayscale
                    rgb[dstIdx] = rgb[dstIdx + 1] = rgb[dstIdx + 2] = curRow[x];
                    break;
                case 4: // Grayscale+Alpha
                    rgb[dstIdx] = rgb[dstIdx + 1] = rgb[dstIdx + 2] = curRow[x * 2];
                    break;
            }
        }

        std::swap(prevRow, curRow);
    }

    return rgb;
}

// Compress data with zlib deflate
std::vector<uint8_t> deflateData(const std::vector<uint8_t>& input) {
    z_stream strm = {};
    deflateInit(&strm, Z_DEFAULT_COMPRESSION);

    size_t bound = deflateBound(&strm, (uLong)input.size());
    std::vector<uint8_t> output(bound);

    strm.next_in = const_cast<uint8_t*>(input.data());
    strm.avail_in = (uInt)input.size();
    strm.next_out = output.data();
    strm.avail_out = (uInt)bound;

    deflate(&strm, Z_FINISH);
    output.resize(strm.total_out);
    deflateEnd(&strm);
    return output;
}

std::string stripFileUri(const std::string& path) {
    const std::string prefix = "file://";
    if (path.rfind(prefix, 0) == 0) {
        return path.substr(prefix.size());
    }
    return path;
}

std::vector<uint8_t> readFileBytes(const std::string& rawPath) {
    std::string path = stripFileUri(rawPath);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        throw std::runtime_error("Cannot open file: " + path);
    }
    auto size = file.tellg();
    file.seekg(0);
    std::vector<uint8_t> buffer(size);
    file.read(reinterpret_cast<char*>(buffer.data()), size);
    return buffer;
}

void computeImagePlacement(int imgW, int imgH, double pageW, double pageH, ImageFit fit,
                           double& x, double& y, double& w, double& h) {
    switch (fit) {
        case ImageFit::FILL:
            x = 0; y = 0; w = pageW; h = pageH;
            break;
        case ImageFit::CONTAIN: {
            double scaleX = pageW / imgW;
            double scaleY = pageH / imgH;
            double scale = std::min(scaleX, scaleY);
            w = imgW * scale;
            h = imgH * scale;
            x = (pageW - w) / 2.0;
            y = (pageH - h) / 2.0;
            break;
        }
        case ImageFit::COVER: {
            double scaleX = pageW / imgW;
            double scaleY = pageH / imgH;
            double scale = std::max(scaleX, scaleY);
            w = imgW * scale;
            h = imgH * scale;
            x = (pageW - w) / 2.0;
            y = (pageH - h) / 2.0;
            break;
        }
        case ImageFit::NONE:
        default:
            w = imgW;
            h = imgH;
            x = (pageW - w) / 2.0;
            y = (pageH - h) / 2.0;
            break;
    }
}

} // anonymous namespace

std::shared_ptr<Promise<void>> HybridNitroImagesToPdf::createPdf(const CreatePdfOptions& options) {
    return Promise<void>::async([options]() {
        const auto& pages = options.pages;
        const std::string outputPath = stripFileUri(options.outputPath);

        if (pages.empty()) {
            throw std::runtime_error("No pages provided");
        }

        struct PageData {
            std::vector<uint8_t> imageBytes; // raw bytes for JPEG, or deflated RGB for PNG
            int imgWidth;
            int imgHeight;
            double pageWidth;
            double pageHeight;
            ImageFit fit;
            bool isJpeg;
        };

        std::vector<PageData> pageDataList;
        pageDataList.reserve(pages.size());

        for (const auto& page : pages) {
            PageData pd;
            auto fileBytes = readFileBytes(page.imagePath);

            if (isJpegFile(fileBytes)) {
                pd.isJpeg = true;
                if (!getJpegDimensions(fileBytes, pd.imgWidth, pd.imgHeight)) {
                    throw std::runtime_error("Cannot read JPEG dimensions: " + page.imagePath);
                }
                pd.imageBytes = std::move(fileBytes);
            } else if (isPngFile(fileBytes)) {
                pd.isJpeg = false;
                // Decode PNG to raw RGB, then deflate for PDF
                auto rgb = decodePngToRGB(fileBytes, pd.imgWidth, pd.imgHeight);
                pd.imageBytes = deflateData(rgb);
            } else {
                throw std::runtime_error("Unsupported image format (only JPEG and PNG): " + page.imagePath);
            }

            pd.pageWidth = page.width.has_value() ? page.width.value() : (double)pd.imgWidth;
            pd.pageHeight = page.height.has_value() ? page.height.value() : (double)pd.imgHeight;
            pd.fit = page.imageFit.has_value() ? page.imageFit.value() : ImageFit::FILL;

            pageDataList.push_back(std::move(pd));
        }

        // Write PDF
        std::ofstream outFile(outputPath, std::ios::binary);
        if (!outFile.is_open()) {
            throw std::runtime_error("Cannot open output file: " + outputPath);
        }

        std::vector<size_t> objOffsets;

        outFile << "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";

        // Obj 1: Catalog
        objOffsets.push_back((size_t)outFile.tellp());
        outFile << "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n";

        // Obj 2: Pages
        // Each page has 3 objects: image, content stream, page
        // So page obj numbers are: 2 + i*3 + 3 for each i (5, 8, 11, ...)
        std::vector<int> pageObjNums;
        for (size_t i = 0; i < pageDataList.size(); i++) {
            pageObjNums.push_back(3 + (int)i * 3 + 2); // imgObj=3+i*3, contentObj=3+i*3+1, pageObj=3+i*3+2
        }

        objOffsets.push_back((size_t)outFile.tellp());
        outFile << "2 0 obj\n<< /Type /Pages /Kids [";
        for (int pn : pageObjNums) {
            outFile << " " << pn << " 0 R";
        }
        outFile << " ] /Count " << pageObjNums.size() << " >>\nendobj\n";

        // Write per-page objects
        for (size_t i = 0; i < pageDataList.size(); i++) {
            const auto& pd = pageDataList[i];
            int imgObj = 3 + (int)i * 3;
            int contentObj = imgObj + 1;
            int pageObj = imgObj + 2;

            // Image XObject
            objOffsets.push_back((size_t)outFile.tellp());
            outFile << imgObj << " 0 obj\n"
                    << "<< /Type /XObject /Subtype /Image"
                    << " /Width " << pd.imgWidth
                    << " /Height " << pd.imgHeight
                    << " /BitsPerComponent 8"
                    << " /ColorSpace /DeviceRGB"
                    << " /Length " << pd.imageBytes.size()
                    << " /Filter " << (pd.isJpeg ? "/DCTDecode" : "/FlateDecode")
                    << " >>\nstream\r\n";
            outFile.write(reinterpret_cast<const char*>(pd.imageBytes.data()), pd.imageBytes.size());
            outFile << "\r\nendstream\nendobj\n";

            // Content stream
            double x, y, w, h;
            computeImagePlacement(pd.imgWidth, pd.imgHeight, pd.pageWidth, pd.pageHeight, pd.fit, x, y, w, h);
            std::ostringstream cs;
            cs << "q " << w << " 0 0 " << h << " " << x << " " << y << " cm /Img" << i << " Do Q";
            std::string content = cs.str();

            objOffsets.push_back((size_t)outFile.tellp());
            outFile << contentObj << " 0 obj\n<< /Length " << content.size() << " >>\nstream\r\n"
                    << content << "\r\nendstream\nendobj\n";

            // Page object
            objOffsets.push_back((size_t)outFile.tellp());
            outFile << pageObj << " 0 obj\n<< /Type /Page /Parent 2 0 R"
                    << " /MediaBox [0 0 " << pd.pageWidth << " " << pd.pageHeight << "]"
                    << " /Contents " << contentObj << " 0 R"
                    << " /Resources << /XObject << /Img" << i << " " << imgObj << " 0 R >> >>"
                    << " >>\nendobj\n";
        }

        // Cross-reference table
        size_t xrefOffset = (size_t)outFile.tellp();
        outFile << "xref\n0 " << (objOffsets.size() + 1) << "\n";
        outFile << "0000000000 65535 f \r\n";
        for (size_t off : objOffsets) {
            char buf[22];
            snprintf(buf, sizeof(buf), "%010lu 00000 n \r\n", (unsigned long)off);
            outFile << buf;
        }

        // Trailer
        outFile << "trailer\n<< /Size " << (objOffsets.size() + 1) << " /Root 1 0 R >>\n";
        outFile << "startxref\n" << xrefOffset << "\n%%EOF\n";

        outFile.close();
        if (outFile.fail()) {
            throw std::runtime_error("Failed to write PDF: " + outputPath);
        }
    });
}

}
