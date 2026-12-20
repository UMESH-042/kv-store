#include "kv_store.h"
#include <iostream>

int main(int argc, char** argv) try {
    std::string cmd = argc>=3 ? argv[2] : "";
    if (argc>=3) {
        KVStore db(argv[1]);
        if (cmd=="put" && argc==5) db.put(argv[3],argv[4]);
        else if (cmd=="del" && argc==4) db.erase(argv[3]);
        else if (cmd=="flush" && argc==3) db.flush();
        else if (cmd=="compact" && argc==3) db.compact();
        else if (cmd=="get" && argc==4) {
            auto v=db.get(argv[3]);
            if (!v) return 1;
            std::cout << *v << '\n';
        } else if (cmd=="scan" && (argc==3 || argc==4)) {
            for (auto& [key,value] : db.scan(argc==4 ? argv[3] : ""))
                std::cout << key << '\t' << *value << '\n';
        } else throw std::invalid_argument("invalid command or arguments");
        return 0;
    }
    throw std::invalid_argument("kv DIR {put KEY VALUE|get KEY|del KEY|scan [PREFIX]|flush|compact}");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
