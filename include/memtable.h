#pragma once
#include<bits/stdc++.h>
#include <cstddef>
#include "slice.h"

using namespace std;

enum class EntryType{
    PUT,DEL
};

struct Entry{
    EntryType type;
    vector<uint8_t> value;
};

class MemTable{
    public:
    MemTable(){

    }

    private:
    map<Slice,Entry,SliceComparator> table_;
    size_t approx_size_;
    
};

