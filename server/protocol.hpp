#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <stdexcept>
#include <string>
#include <utility>

namespace wire {

using namespace std;

constexpr size_t max_frame = 65536;
constexpr size_t max_queue = 256 * 1024;

// Заголовок — 4 байта длины сообщения от старшего байта к младшему.
inline string frame(const string &body) {
    if (body.empty() || body.size() > max_frame)
        throw runtime_error("Invalid frame size");
    const auto size = static_cast<uint32_t>(body.size());
    string result(4, '\0');
    for (int i = 0; i < 4; ++i)
        result[i] = static_cast<char>(size >> (24 - 8 * i));
    return result + body;
}

// TCP передаёт поток байтов: один кадр может прийти несколькими чтениями.
// Неполные данные остаются в буфере до получения продолжения.
class Decoder {
    string bytes_;

  public:
    void append(const char *data, size_t size) {
        if (bytes_.size() + size > max_queue)
            throw runtime_error("Input buffer limit");
        bytes_.append(data, size);
    }
    bool pending() const {
        return !bytes_.empty();
    }
    bool next(string &value) {
        if (bytes_.size() < 4)
            return false;
        uint32_t size = 0;
        for (int i = 0; i < 4; ++i)
            size = (size << 8) | static_cast<unsigned char>(bytes_[i]);
        // Проверяем длину сразу после чтения заголовка. При неверном размере
        // нет смысла ждать, пока придёт всё тело сообщения.
        if (size == 0 || size > max_frame)
            throw runtime_error("Invalid frame length");
        if (bytes_.size() < size + 4)
            return false;
        value = bytes_.substr(4, size);
        // Одно чтение могло захватить начало следующего кадра. Оставляем его в буфере.
        bytes_.erase(0, size + 4);
        return true;
    }
};

// send может передать часть кадра. Храним смещение и продолжаем с него при следующей отправке.
class Outbox {
    deque<string> frames_;
    size_t offset_ = 0;
    size_t bytes_ = 0;

  public:
    // Медленный клиент отключается, если его исходящая очередь превысит лимит.
    bool push(const string &value) {
        auto bytes = frame(value);
        if (bytes_ + bytes.size() > max_queue)
            return false;
        bytes_ += bytes.size();
        frames_.push_back(std::move(bytes));
        return true;
    }
    bool empty() const {
        return frames_.empty();
    }
    const char *data() const {
        return frames_.front().data() + offset_;
    }
    size_t size() const {
        return frames_.front().size() - offset_;
    }
    void consume(size_t size) {
        offset_ += size;
        bytes_ -= size;
        // Пока кадр отправлен лишь частично, он остаётся первым в очереди.
        if (offset_ == frames_.front().size()) {
            frames_.pop_front();
            offset_ = 0;
        }
    }
};
}
