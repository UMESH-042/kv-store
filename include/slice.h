#pragma once
#include<bits/stdc++.h>
#include <cstddef>
#include <cstdint>
using namespace std;

struct Slice{
    const uint8_t* data;
    size_t size;
    
    Slice(){
        data = nullptr;
        size = 0;
    }

    Slice(const uint8_t* d, size_t s){
        data = d;
        size = s;
    }

};



// this is we are doing custom comparator like we used to do in DSA 

struct SliceComparator{

    bool operator()(const Slice& a, const Slice& b) const{
        size_t min_len = a.size < b.size ? a.size : b.size;
        int cmp = memcmp(a.data,b.data,min_len);
        if(cmp<0){
            return true;
        }else if(cmp>0){
            return false;
        }

        return a.size<b.size;
    }

};

