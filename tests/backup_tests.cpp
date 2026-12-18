#include "backup_archive.hpp"
int main(){
    using namespace repaste::backup;
    Archive a,b;
    a.sections[history]={1,2,3};a.sections[secrets]={4,5};
    Bytes file;
    if(!seal(a,L"synthetic backup password",file)||!unseal(file,L"synthetic backup password",b))return 1;
    if(b.sections[history]!=a.sections[history]||b.sections[secrets]!=a.sections[secrets]||b.has(prompts))return 2;
    if(unseal(file,L"incorrect backup password",b))return 3;
    file.back()^=1;if(unseal(file,L"synthetic backup password",b))return 4;
    SecretBytes plain;
    if(!pack(a,plain))return 5;
    plain.push_back(0);if(unpack(plain,b))return 6;
    plain.pop_back();plain[0]=128;if(unpack(plain,b))return 7;
    if(b.sections[secrets]!=a.sections[secrets])return 8;
    return 0;
}
