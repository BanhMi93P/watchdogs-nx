#pragma once
/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <atomic>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/string/key.h>
#include <rex/sys_counters.h>
#include <rex/system/xobject.h>
#include <rex/system/xtypes.h>
#include <rex/thread/mutex.h>

namespace rex::stream {
class ByteStream;
}  // namespace rex::stream

namespace rex::system::util {

class ObjectTable {
 public:
  ObjectTable();
  ~ObjectTable();

  void Reset();

  X_STATUS AddHandle(XObject* object, X_HANDLE* out_handle);
  X_STATUS DuplicateHandle(X_HANDLE orig, X_HANDLE* out_handle);
  X_STATUS RetainHandle(X_HANDLE handle);
  X_STATUS ReleaseHandle(X_HANDLE handle);
  X_STATUS RemoveHandle(X_HANDLE handle);

  bool Save(stream::ByteStream* stream);
  bool Restore(stream::ByteStream* stream);

  // Restores a XObject reference with a handle. Mainly for internal use - do
  // not use.
  X_STATUS RestoreHandle(X_HANDLE handle, XObject* object);

  template <typename T>
  object_ref<T> LookupObject(X_HANDLE handle) {
    auto object = LookupObject(handle, false);
    if (object) {
      if (object->type() != T::kObjectType) {
        object->Release();
        return object_ref<T>();
      }
    }
    auto result = object_ref<T>(reinterpret_cast<T*>(object));
    return result;
  }

  // Game-code batch 4, idea 256: f(object) on the object behind a handle, while no writer can take it out of the table
  // (the reader stripes), so it needs no reference: two atomic operations where a lookup
  // and its release were four. Only for an f of a few instructions that never blocks; false: not called (no such handle,
  // or a writer is at work: use LookupObject), or f's answer. PeekAllowed() must have said yes once: from then on the
  // writers wait for these readers.
  static bool PeekAllowed();
  template <typename F>
  [[gnu::always_inline]] inline bool Peek(X_HANDLE handle, uint32_t stripe, F&& f) {
    ReaderStripe& readers = reader_stripes_[stripe & (kReaderStripes - 1u)];
    bool done = false;
    readers.count.fetch_add(1u, std::memory_order_seq_cst);
    if (writer_active_.load(std::memory_order_seq_cst) == 0u) [[likely]] {
      const uint32_t slot = GetHandleSlot(handle);
      if (slot < table_capacity_) {
        if (XObject* object = table_[slot].object) done = f(object);
      }
    }
    readers.count.fetch_sub(1u, std::memory_order_release);
    return done;
  }

  // Non-blocking fast borrow under the reader stripe handshake (no Retain/Release when striped).
  // Caller's callback MUST be non-blocking and MUST NOT mutate the ObjectTable.
  template <typename T, typename Fn>
  bool WithObject(X_HANDLE handle, Fn&& fn) {
    if (FastLookupMode() == 3u) {
      if (!handle) [[unlikely]] {
        return false;
      }
      if (handle >= 0xFFFFFFFEu) [[unlikely]] {
        handle = TranslateHandle(handle);
        if (!handle) {
          return false;
        }
      }
      uint32_t stripe = 0;
      bool nested = false;
      if (TryEnterFastRead(stripe, nested)) [[likely]] {
        REX_SYS_COUNT(rex::syscount::kObjLookup, 1);
        const uint32_t slot = GetHandleSlot(handle);
        XObject* object = (slot < table_capacity_) ? table_[slot].object : nullptr;
        if (object && object->type() == T::kObjectType) {
          fn(reinterpret_cast<T*>(object));
          LeaveFastRead(stripe, nested);
          return true;
        }
        LeaveFastRead(stripe, nested);
        return false;
      }
    }
    auto ref = LookupObject<T>(handle);
    if (!ref) {
      return false;
    }
    fn(ref.get());
    return true;
  }

  X_STATUS AddNameMapping(const std::string_view name, X_HANDLE handle);
  void RemoveNameMapping(const std::string_view name);
  X_STATUS GetObjectByName(const std::string_view name, X_HANDLE* out_handle);
  template <typename T>
  std::vector<object_ref<T>> GetObjectsByType(XObject::Type type) {
    std::vector<object_ref<T>> results;
    GetObjectsByType(type, reinterpret_cast<std::vector<object_ref<XObject>>*>(&results));
    return results;
  }

  template <typename T>
  std::vector<object_ref<T>> GetObjectsByType() {
    std::vector<object_ref<T>> results;
    GetObjectsByType(T::kObjectType, reinterpret_cast<std::vector<object_ref<XObject>>*>(&results));
    return results;
  }

  std::vector<object_ref<XObject>> GetAllObjects();
  void PurgeAllObjects();  // Purges the object table of all guest objects

 private:
  struct ObjectTableEntry {
    int handle_ref_count = 0;
    XObject* object = nullptr;
  };

  ObjectTableEntry* LookupTable(X_HANDLE handle);
  XObject* LookupObject(X_HANDLE handle, bool already_locked);
  void GetObjectsByType(XObject::Type type, std::vector<object_ref<XObject>>* results);

  X_HANDLE TranslateHandle(X_HANDLE handle);
  static constexpr uint32_t GetHandleSlot(X_HANDLE handle) {
    return (handle - XObject::kHandleBase) >> 2;
  }
  X_STATUS FindFreeSlot(uint32_t* out_slot);
  X_STATUS RemoveHandleLocked(X_HANDLE handle, XObject** out_release);
  bool Resize(uint32_t new_capacity);

  rex::thread::global_critical_region global_critical_region_;
  std::mutex name_mutex_;
  // blur-nx (2026-11-13, #56 of Blur's docs/cpu-near-exact-50-1113.md, exact): LookupObject takes this, not the
  // global critical region (kernel_handle_lookup_own_lock). Every writer of table_, table_capacity_ or an entry's
  // object holds the global critical region as before and this lock too, only around the write itself (no call out
  // while holding it), so a lookup sees a whole entry and retains its object before a removal can release it.
  // Order: the global critical region, then this.
  std::mutex table_mutex_;
  struct ScopedTableWriteLock;
  struct alignas(64) ReaderStripe {
    std::atomic<uint32_t> count{0};
  };
  static constexpr uint32_t kReaderStripes = 64;
  ReaderStripe reader_stripes_[kReaderStripes];
  std::atomic<uint32_t> writer_active_{0};
  std::atomic<uint32_t> next_reader_stripe_{0};
  static std::atomic<int8_t> lookup_mode_;
  static uint8_t InitLookupMode();
  [[gnu::always_inline]] static inline uint8_t FastLookupMode() {
    int8_t mode = lookup_mode_.load(std::memory_order_relaxed);
    if (mode < 0) [[unlikely]] {
      return InitLookupMode();
    }
    return uint8_t(mode);
  }
  struct FastReadTlsState {
    uint32_t stripe = UINT32_MAX;
    uint32_t depth = 0;
  };
  [[gnu::always_inline]] static inline FastReadTlsState& FastReadTls() {
    thread_local FastReadTlsState state;
    return state;
  }
  [[gnu::always_inline]] inline bool TryEnterFastRead(uint32_t& out_stripe, bool& out_nested) {
    FastReadTlsState& tls = FastReadTls();
    uint32_t stripe = tls.stripe;
    if (stripe == UINT32_MAX) [[unlikely]] {
      stripe = next_reader_stripe_.fetch_add(1u, std::memory_order_relaxed);
      if (stripe >= kReaderStripes - 1u) {
        stripe = kReaderStripes - 1u;
      }
      tls.stripe = stripe;
    }
    out_stripe = stripe;
    if (stripe < kReaderStripes - 1u) [[likely]] {
      if (tls.depth > 0u) [[unlikely]] {
        ++tls.depth;
        out_nested = true;
        return true;
      }
      reader_stripes_[stripe].count.store(1u, std::memory_order_seq_cst);
      if (writer_active_.load(std::memory_order_seq_cst) == 0u) [[likely]] {
        tls.depth = 1u;
        out_nested = false;
        return true;
      }
      reader_stripes_[stripe].count.store(0u, std::memory_order_release);
      return false;
    }
    reader_stripes_[stripe].count.fetch_add(1u, std::memory_order_seq_cst);
    if (writer_active_.load(std::memory_order_seq_cst) == 0u) [[likely]] {
      out_nested = false;
      return true;
    }
    reader_stripes_[stripe].count.fetch_sub(1u, std::memory_order_release);
    return false;
  }
  [[gnu::always_inline]] inline void LeaveFastRead(uint32_t stripe, bool nested) {
    if (stripe < kReaderStripes - 1u) [[likely]] {
      --FastReadTls().depth;
      if (!nested) [[likely]] {
        reader_stripes_[stripe].count.store(0u, std::memory_order_release);
      }
      return;
    }
    reader_stripes_[stripe].count.fetch_sub(1u, std::memory_order_release);
  }
  uint32_t table_capacity_ = 0;
  ObjectTableEntry* table_ = nullptr;
  uint32_t last_free_entry_ = 0;
  uint32_t scan_from_ = 1;
  std::unordered_map<string::string_key_case, X_HANDLE> name_table_;
};

// Generic lookup
template <>
object_ref<XObject> ObjectTable::LookupObject<XObject>(X_HANDLE handle);

}  // namespace rex::system::util
