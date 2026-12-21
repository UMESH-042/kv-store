#pragma once
#include "files.h"
#include <cstddef>
#include <limits>
#ifndef _WIN32
#include <sys/mman.h>
#endif

// Only immutable, locked-store SSTables may be mapped. If mapping fails,
// the caller retains the checked file-read path. No view escapes
// the table lifetime. Cached blocks own their data independently.
class TableMapping {
    const char* data_=nullptr;
    size_t size_=0;
public:
    TableMapping()=default;
    TableMapping(const TableMapping&)=delete;
    TableMapping& operator=(const TableMapping&)=delete;
    void open(int fd,uint64_t length) {
#ifndef KVSTORE_NO_MMAP
        if (!length || length>static_cast<uint64_t>(std::numeric_limits<std::ptrdiff_t>::max())) return;
        size_=static_cast<size_t>(length);
#ifdef _WIN32
        HANDLE file=reinterpret_cast<HANDLE>(_get_osfhandle(fd));
        HANDLE mapping=CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr);
        if (!mapping) return;
        data_=static_cast<const char*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,0));
        CloseHandle(mapping);
#else
        void* address=mmap(nullptr,size_,PROT_READ,MAP_SHARED,fd,0);
        if (address!=MAP_FAILED) data_=static_cast<const char*>(address);
#endif
#else
        (void)fd;
        (void)length;
#endif
    }
    const char* data() const { return data_; }
    ~TableMapping() {
        if (!data_) return;
#ifdef _WIN32
        UnmapViewOfFile(data_);
#else
        munmap(const_cast<char*>(data_),size_);
#endif
    }
};
