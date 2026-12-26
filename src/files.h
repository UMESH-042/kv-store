#pragma once
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
#include <system_error>
#include <fcntl.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <sys/file.h>
#include <unistd.h>
#endif

namespace files {
enum class Mode { lock, table, log, temporary };
inline int64_t checked(int64_t result) {
    if (result < 0) throw std::system_error(errno, std::generic_category());
    return result;
}

#ifdef _WIN32
[[noreturn]] inline void win_error() {
    throw std::system_error(static_cast<int>(GetLastError()),std::system_category());
}
inline int acquire(const std::string& path, Mode mode) {
    // Sorted runs are immutable. Only the LOCK file requires exclusive access.
    DWORD share = mode==Mode::lock ? 0 : FILE_SHARE_READ | FILE_SHARE_DELETE;
    DWORD access = mode==Mode::table ? GENERIC_READ : GENERIC_READ|GENERIC_WRITE;
    DWORD creation = mode==Mode::table ? OPEN_EXISTING :
        (mode==Mode::temporary ? CREATE_ALWAYS : OPEN_ALWAYS);
    HANDLE h = CreateFileA(path.c_str(),access,share,nullptr,creation,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (h==INVALID_HANDLE_VALUE) win_error();
    int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h),_O_BINARY|(mode==Mode::table ? _O_RDONLY : _O_RDWR));
    if (fd<0) {
        int err=errno;
        CloseHandle(h);
        throw std::system_error(err,std::generic_category());
    }
    return fd;
}
inline void release(int fd) { _close(fd); }
inline int64_t end(int fd) { return checked(_lseeki64(fd,0,SEEK_END)); }
inline void sync(int fd) { checked(_commit(fd)); }
inline void truncate(int fd,int64_t length) {
    auto err=_chsize_s(fd,length);
    if (err) throw std::system_error(err,std::generic_category());
}
// Shared table handles need external serialization of the seek/read pair.
inline int64_t read(int fd,char* buf,size_t n,int64_t offset) {
    checked(_lseeki64(fd,offset,SEEK_SET));
    return checked(_read(fd,buf,static_cast<unsigned>(n)));
}
inline int64_t write(int fd,const char* buf,size_t n) {
    return checked(_write(fd,buf,static_cast<unsigned>(n)));
}
inline void replace(const std::string& from,const std::string& to) {
    if (!MoveFileExA(from.c_str(),to.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        win_error();
}
inline void sync_directory(const std::string&) {} // No portable directory fsync on Windows.
#else
inline int acquire(const std::string& path, Mode mode) {
    int flags=mode==Mode::table ? O_RDONLY : O_RDWR;
    if (mode==Mode::temporary) flags|=O_TRUNC;
    if (mode==Mode::log) flags|=O_APPEND;
    int fd=static_cast<int>(checked(::open(path.c_str(),flags|(mode==Mode::table ? 0 : O_CREAT),0600)));
    if (mode==Mode::lock && flock(fd,LOCK_EX|LOCK_NB)<0) {
        int err=errno;
        close(fd);
        throw std::system_error(err,std::generic_category());
    }
    return fd;
}
inline void release(int fd) { close(fd); }
inline int64_t end(int fd) { return checked(lseek(fd,0,SEEK_END)); }
inline void sync(int fd) { checked(fsync(fd)); }
inline void truncate(int fd,int64_t length) { checked(ftruncate(fd,length)); }
inline int64_t read(int fd,char* buf,size_t n,int64_t offset) {
    return checked(pread(fd,buf,n,offset));
}
inline int64_t write(int fd,const char* buf,size_t n) { return checked(::write(fd,buf,n)); }
inline void replace(const std::string& from,const std::string& to) {
    checked(rename(from.c_str(),to.c_str()));
}
inline void sync_directory(const std::string& dir) {
    int fd=static_cast<int>(checked(open(dir.c_str(),O_DIRECTORY|O_RDONLY)));
    int result=fsync(fd);
    int saved=errno;
    close(fd);
    if (result<0) throw std::system_error(saved,std::generic_category());
}
#endif
}
