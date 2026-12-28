#include "font_memory.h"

#include <Arduino.h>
#include <FSImpl.h>
#include <esp32/himem.h>
#include <algorithm>
#include <memory>

// The high memory driver asks for the PSRAM size from a static constructor and aborts if
// PSRAM is off, but Arduino turns it on only later. The linker redirects that call here
// (--wrap in platformio.ini) so PSRAM can be enabled first.
extern "C" size_t __real_esp_spiram_get_size();
extern "C" size_t __wrap_esp_spiram_get_size() {
    return psramInit() ? __real_esp_spiram_get_size() : 4 * 1024 * 1024;
}

namespace {

constexpr size_t BLOCK = ESP_HIMEM_BLKSZ;  // 32 KB, the unit of bank switching
constexpr size_t WINDOWS = 4;

// Keeps the most recently used blocks mapped into the address space.
class HighMemory {
public:
    bool allocate(size_t size) {
        const size_t rounded = (size + BLOCK - 1) / BLOCK * BLOCK;
        if (esp_himem_get_free_size() < rounded || esp_himem_alloc(rounded, &memory_) != ESP_OK) return false;
        if (esp_himem_alloc_map_range(BLOCK * WINDOWS, &range_) != ESP_OK) {
            esp_himem_free(memory_);
            return false;
        }
        return true;
    }

    uint8_t* map(size_t block) {
        Window* oldest = &windows_[0];
        for (Window& window : windows_) {
            if (window.address && window.block == block) {
                window.usedAt = ++clock_;
                return window.address;
            }
            if (window.usedAt < oldest->usedAt) oldest = &window;
        }
        const size_t rangeOffset = static_cast<size_t>(oldest - windows_) * BLOCK;
        if (oldest->address) esp_himem_unmap(range_, oldest->address, BLOCK);
        oldest->address = nullptr;
        void* address = nullptr;
        if (esp_himem_map(memory_, range_, block * BLOCK, rangeOffset, BLOCK, 0, &address) != ESP_OK) return nullptr;
        oldest->address = static_cast<uint8_t*>(address);
        oldest->block = block;
        oldest->usedAt = ++clock_;
        return oldest->address;
    }

private:
    struct Window {
        uint8_t* address = nullptr;
        size_t block = 0;
        uint32_t usedAt = 0;
    };
    esp_himem_handle_t memory_ = nullptr;
    esp_himem_rangehandle_t range_ = nullptr;
    Window windows_[WINDOWS];
    uint32_t clock_ = 0;
};

HighMemory memory;
size_t storedSize = 0;

class MemoryFile : public fs::FileImpl {
public:
    size_t read(uint8_t* out, size_t size) override {
        size = std::min(size, storedSize - position_);
        size_t done = 0;
        while (done < size) {
            const size_t offset = position_ % BLOCK;
            const size_t part = std::min(size - done, BLOCK - offset);
            const uint8_t* block = memory.map(position_ / BLOCK);
            if (!block) break;
            memcpy(out + done, block + offset, part);
            position_ += part;
            done += part;
        }
        return done;
    }
    bool seek(uint32_t offset, fs::SeekMode mode) override {
        const size_t base = mode == fs::SeekSet ? 0 : mode == fs::SeekCur ? position_ : storedSize;
        // The caller passes signed offsets through this unsigned parameter.
        const int64_t target = static_cast<int64_t>(base) + static_cast<int32_t>(offset);
        if (target < 0 || target > static_cast<int64_t>(storedSize)) return false;
        position_ = static_cast<size_t>(target);
        return true;
    }
    size_t position() const override { return position_; }
    size_t size() const override { return storedSize; }
    operator bool() override { return true; }

    size_t write(const uint8_t*, size_t) override { return 0; }
    void flush() override {}
    bool setBufferSize(size_t) override { return true; }
    void close() override {}
    time_t getLastWrite() override { return 0; }
    const char* path() const override { return "/font"; }
    const char* name() const override { return "font"; }
    boolean isDirectory() override { return false; }
    fs::FileImplPtr openNextFile(const char*) override { return nullptr; }
    boolean seekDir(long) override { return false; }
    String getNextFileName() override { return String(); }
    String getNextFileName(bool*) override { return String(); }
    void rewindDirectory() override {}

private:
    size_t position_ = 0;
};

// Holds a single file, so every path opens it.
class MemoryFs : public fs::FSImpl {
public:
    fs::FileImplPtr open(const char*, const char*, const bool) override {
        return storedSize ? std::make_shared<MemoryFile>() : nullptr;
    }
    bool exists(const char*) override { return storedSize != 0; }
    bool rename(const char*, const char*) override { return false; }
    bool remove(const char*) override { return false; }
    bool mkdir(const char*) override { return false; }
    bool rmdir(const char*) override { return false; }
};

}  // namespace

bool fontMemoryLoad(fs::FS& source, const char* path) {
    const uint32_t startedAt = millis();
    fs::File file = source.open(path, "r");
    const size_t size = file ? file.size() : 0;
    if (size == 0 || !memory.allocate(size)) {
        Serial.printf("[Font] No room in high memory (size=%u, free=%u)\n",
                      size, esp_himem_get_free_size());
        return false;
    }
    for (size_t offset = 0; offset < size; offset += BLOCK) {
        uint8_t* block = memory.map(offset / BLOCK);
        const size_t part = std::min(size - offset, BLOCK);
        if (!block || file.read(block, part) != part) {
            Serial.printf("[Font] Copy failed at %u\n", offset);
            return false;
        }
    }
    storedSize = size;
    Serial.printf("[Font] Loaded %u bytes in %lu ms\n", size, (unsigned long)(millis() - startedAt));
    return true;
}

fs::FS& fontMemory() {
    static fs::FS instance(std::make_shared<MemoryFs>());
    return instance;
}
