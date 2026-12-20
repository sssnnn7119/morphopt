#include "animation.h"

#include <QDataStream>
#include <QHash>

#include <algorithm>
#include <vector>

namespace morphopt::ui
{
    namespace
    {
        /// Fit a local palette to each frame without dithering solid backgrounds or field legends.
        QImage indexedFrame(const QImage &input)
        {
            const auto rgb = input.convertToFormat(QImage::Format_RGB32);
            QImage image(input.size(), QImage::Format_Indexed8);
            if (image.isNull() || rgb.isNull())
            {
                return {};
            }
            struct Bin
            {
                qint64 r = 0, g = 0, b = 0, count = 0;
                uchar index = 0;
            };
            std::vector<Bin> bins(1 << 15);
            const auto key = [](QRgb color)
            { return (qRed(color) >> 3) << 10 | (qGreen(color) >> 3) << 5 | (qBlue(color) >> 3); };
            std::vector<int> colors;
            for (int y = 0; y < rgb.height(); ++y)
            {
                const auto row = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
                for (int x = 0; x < rgb.width(); ++x)
                {
                    const int id = key(row[x]);
                    auto &bin = bins[id];
                    if (!bin.count++)
                    {
                        colors.push_back(id);
                    }
                    bin.r += qRed(row[x]);
                    bin.g += qGreen(row[x]);
                    bin.b += qBlue(row[x]);
                }
            }

            // Median cut over occupied RGB bins. Each split bisects the longest color axis.
            QList<QRgb> palette;
            const auto split = [&](const auto &self, auto first, auto last, int depth) -> void
            {
                if (depth && last - first > 1)
                {
                    int spread = -1, axis = 0;
                    for (int shift : {10, 5, 0})
                    {
                        const auto channel = [shift](int id) { return (id >> shift) & 31; };
                        const auto [a, b] = std::minmax_element(first, last, [channel](int i, int j)
                                                                { return channel(i) < channel(j); });
                        const auto range = channel(*b) - channel(*a);
                        if (range > spread)
                        {
                            spread = range;
                            axis = shift;
                        }
                    }
                    const auto mid = first + (last - first) / 2;
                    std::nth_element(first, mid, last,
                                     [axis](int i, int j) { return ((i >> axis) & 31) < ((j >> axis) & 31); });
                    self(self, first, mid, depth - 1);
                    self(self, mid, last, depth - 1);
                    return;
                }
                Bin sum;
                for (; first != last; ++first)
                {
                    auto &bin = bins[*first];
                    bin.index = uchar(palette.size());
                    sum.r += bin.r;
                    sum.g += bin.g;
                    sum.b += bin.b;
                    sum.count += bin.count;
                }
                palette.append(qRgb(int(sum.r / sum.count), int(sum.g / sum.count), int(sum.b / sum.count)));
            };
            split(split, colors.begin(), colors.end(), 8);
            image.setColorTable(palette);
            for (int y = 0; y < rgb.height(); ++y)
            {
                const auto source = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
                auto row = image.scanLine(y);
                for (int x = 0; x < rgb.width(); ++x)
                {
                    row[x] = bins[key(source[x])].index;
                }
            }
            return image;
        }

        /// Encode GIF sub-blocks with the frame's 8-bit palette.
        QByteArray imageData(const QImage &p_image)
        {
            constexpr int clear = 256;
            constexpr int stop = clear + 1;
            constexpr int first = stop + 1;
            QByteArray result;
            QHash<int, int> codes;
            codes.reserve(4096);
            int width = 9, next = first, used = 0;
            quint32 pending = 0;
            const auto put = [&](int code)
            {
                pending |= quint32(code) << used;
                used += width;
                while (used >= 8)
                {
                    result.append(char(pending & 0xff));
                    pending >>= 8;
                    used -= 8;
                }
                // The decoder learns a new entry after reading its next prefix.
                if (next == (1 << width) && width < 12)
                {
                    ++width;
                }
            };

            put(clear);
            int prefix = -1;
            for (int y = 0; y < p_image.height(); ++y)
            {
                const auto row = p_image.constScanLine(y);
                for (int x = 0; x < p_image.width(); ++x)
                {
                    const auto color = row[x];
                    if (prefix < 0)
                    {
                        prefix = color;
                        continue;
                    }
                    const auto key = (prefix << 8) | color;
                    if (const auto found = codes.value(key, -1); found >= 0)
                    {
                        prefix = found;
                        continue;
                    }
                    put(prefix);
                    if (next == 4096)
                    {
                        put(clear);
                        codes.clear();
                        next = first;
                        width = 9;
                    }
                    else
                    {
                        codes.insert(key, next++);
                    }
                    prefix = color;
                }
            }
            put(prefix);
            put(stop);
            if (used)
            {
                result.append(char(pending & 0xff));
            }
            return result;
        }
    }

    Animation::Animation(const QString &p_file) : m_file(p_file)
    {
    }

    bool Animation::append(const QImage &p_frame, int p_delayMs)
    {
        if (p_frame.isNull() || p_frame.width() > 65535 || p_frame.height() > 65535)
        {
            return false;
        }
        if (!m_file.isOpen() && !m_file.open(QIODevice::WriteOnly))
        {
            return false;
        }
        QDataStream out(&m_file);
        out.setByteOrder(QDataStream::LittleEndian);
        if (m_size.isEmpty())
        {
            m_size = p_frame.size();
            out.writeRawData("GIF89a", 6);
            out << quint16(m_size.width()) << quint16(m_size.height()) << quint8(0x70) << quint16(0);
            out.writeRawData("\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00", 19);
        }
        if (p_frame.size() != m_size)
        {
            return false;
        }
        const auto image = indexedFrame(p_frame);
        if (image.isNull())
        {
            return false;
        }
        out << quint8(0x21) << quint8(0xf9) << quint8(4) << quint8(4)
            << quint16(std::clamp((p_delayMs + 5) / 10, 1, 65535)) << quint16(0);
        out << quint8(0x2c) << quint32(0) << quint16(m_size.width()) << quint16(m_size.height()) << quint8(0x87);
        auto colors = image.colorTable();
        colors.resize(256);
        for (const auto color : colors)
        {
            out << quint8(qRed(color)) << quint8(qGreen(color)) << quint8(qBlue(color));
        }
        out << quint8(8);
        const auto data = imageData(image);
        for (qsizetype i = 0; i < data.size(); i += 255)
        {
            const auto size = quint8(std::min<qsizetype>(255, data.size() - i));
            out << size;
            out.writeRawData(data.constData() + i, size);
        }
        out << quint8(0);
        return out.status() == QDataStream::Ok;
    }

    bool Animation::finish()
    {
        return m_file.isOpen() && m_file.putChar(';') && m_file.commit();
    }
}
