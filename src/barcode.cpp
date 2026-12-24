#include "app.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <numeric>

namespace qf {
namespace {
struct Mono {
    int w{},h{};
    std::vector<uint8_t> black;
    bool contains(int x,int y) const { return x>=0 && x<w && y>=0 && y<h; }
    bool at(int x,int y) const { return contains(x,y) && black[static_cast<size_t>(y)*w+x]!=0; }
};
Mono threshold(const Image& image) {
    double scale=std::min(1.0,1536.0/std::max(image.width(),image.height()));
    Mono output{std::max(1,static_cast<int>(std::lround(image.width()*scale))),
        std::max(1,static_cast<int>(std::lround(image.height()*scale))),{}};
    std::array<uint32_t,256> histogram{};
    output.black.resize(static_cast<size_t>(output.w)*output.h);
    uint64_t total=0;
    for (int y=0;y<output.h;++y) for (int x=0;x<output.w;++x) {
        auto p=image.at(std::min(image.width()-1,static_cast<int>(x/scale)),std::min(image.height()-1,static_cast<int>(y/scale)));
        unsigned a=p>>24;
        unsigned luminance=(((p>>16)&255)*54+((p>>8)&255)*183+(p&255)*19)>>8;
        auto value=(luminance*a+255*(255-a))/255;
        histogram[value]++;
        total+=value;
        output.black[static_cast<size_t>(y)*output.w+x]=static_cast<uint8_t>(value);
    }
    uint64_t count=0,sum=0;
    double best=-1;
    int cutoff=127;
    for (unsigned i=0;i<255;++i) {
        count+=histogram[i];sum+=histogram[i]*i;
        if (!count || count==output.black.size()) continue;
        double delta=static_cast<double>(sum)/count-static_cast<double>(total-sum)/(output.black.size()-count);
        double score=delta*delta*count*(output.black.size()-count);
        if (score>best) { best=score; cutoff=static_cast<int>(i); }
    }
    for (auto& p:output.black) p=static_cast<uint8_t>(p<=cutoff);
    return output;
}
using Runs=std::array<int,5>;
double finderUnit(const Runs& r) {
    auto unit=std::accumulate(r.begin(),r.end(),0)/7.0;
    if (unit<0.9) return 0;
    for (size_t i=0;i<r.size();++i) {
        double ideal=unit*(i==2 ? 3 : 1);
        if (!r[i] || std::abs(r[i]-ideal)>ideal*(i==2 ? 0.48 : 0.78)) return 0;
    }
    return unit;
}
struct Finder { double x,y,unit; int votes; };
std::optional<Finder> crossCheck(const Mono& m,int x,int y,double horizontal) {
    if (!m.at(x,y)) return {};
    Runs runs{};
    int top=y,bottom=y,cap=static_cast<int>(horizontal*7+8);
    while (top>=0 && m.at(x,top) && runs[2]<cap) { --top; ++runs[2]; }
    while (bottom+1<m.h && m.at(x,bottom+1) && runs[2]<cap) { ++bottom; ++runs[2]; }
    double exact=(top+bottom+1)/2.0;
    while (top>=0 && !m.at(x,top) && runs[1]<cap) { --top; ++runs[1]; }
    while (bottom+1<m.h && !m.at(x,bottom+1) && runs[3]<cap) { ++bottom; ++runs[3]; }
    while (top>=0 && m.at(x,top) && runs[0]<cap) { --top; ++runs[0]; }
    while (bottom+1<m.h && m.at(x,bottom+1) && runs[4]<cap) { ++bottom; ++runs[4]; }
    auto vertical=finderUnit(runs);
    if (!vertical || vertical/horizontal<0.55 || vertical/horizontal>1.8) return {};
    return Finder{static_cast<double>(x),exact,(horizontal+vertical)/2,1};
}
std::vector<Finder> finders(const Mono& m) {
    std::vector<Finder> found;
    for (int y=0;y<m.h;++y) {
        Runs runs{};
        bool current=false;
        for (int x=0;x<=m.w;++x) {
            bool sample=m.at(x,y);
            if (sample!=current || x==m.w) {
                if (current) {
                    double step=finderUnit(runs);
                    if (step) {
                        int mid=x-runs[4]-runs[3]-(runs[2]+1)/2;
                        auto candidate=crossCheck(m,mid,y,step);
                        if (candidate) {
                            auto match=std::find_if(found.begin(),found.end(),[&](const Finder& f) {
                                return std::hypot(f.x-candidate->x,f.y-candidate->y)<std::max(3.0,f.unit*1.5) &&
                                    std::abs(f.unit-candidate->unit)<f.unit;
                            });
                            if (match==found.end()) { if (found.size()<512) found.push_back(*candidate); }
                            else {
                                const int votes=match->votes++;
                                match->x=(match->x*votes+candidate->x)/match->votes;
                                match->y=(match->y*votes+candidate->y)/match->votes;
                                match->unit=(match->unit*votes+candidate->unit)/match->votes;
                            }
                        }
                    }
                }
                std::move(runs.begin()+1,runs.end(),runs.begin());
                runs.back()=0;
                current=sample;
            }
            ++runs.back();
        }
    }
    std::sort(found.begin(),found.end(),[](const auto& a,const auto& b){return a.votes>b.votes;});
    if (found.size()>18) found.resize(18);
    return found;
}
struct Layout { Finder a,b,c; double score; int dimension; };
std::vector<Layout> layouts(const std::vector<Finder>& finders) {
    std::vector<Layout> result;
    for (size_t a=0;a<finders.size();++a) for (size_t b=0;b<finders.size();++b) for (size_t c=b+1;c<finders.size();++c) {
        if (a==b || a==c) continue;
        auto v=finders[a],w=finders[b],u=finders[c];
        double x=w.x-v.x,y=w.y-v.y,s=u.x-v.x,t=u.y-v.y;
        auto len=std::hypot(x,y),other=std::hypot(s,t);
        auto unit=(v.unit+w.unit+u.unit)/3;
        if (len<unit*10 || other<unit*10 || len/other>1.4 || other/len>1.4) continue;
        double dot=std::abs((x*s+y*t)/(len*other));
        if (dot>0.26) continue;
        double dim=(len+other)/(unit*2)+7;
        if (dim<18 || dim>61) continue;
        if (x*t-y*s<0) std::swap(w,u);
        int version=std::clamp(static_cast<int>(std::lround((dim-17)/4)),1,10);
        double noise=std::abs(len-other)/std::max(len,other);
        double vote=(v.votes+w.votes+u.votes)/3.0;
        result.push_back({v,w,u,dot+noise+std::abs(17+4*version-dim)/16-std::min(0.55,vote/45),17+4*version});
    }
    std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){return a.score<b.score;});
    if (result.size()>32) result.resize(32);
    return result;
}
Mono sampleGrid(const Mono& data,const Layout& l,int dimension) {
    const auto a=l.a,b=l.b,c=l.c;
    double span=dimension-7.0;
    Mono grid{dimension,dimension,std::vector<uint8_t>(static_cast<size_t>(dimension)*dimension)};
    for (int y=0;y<dimension;++y) for (int x=0;x<dimension;++x) {
        double dx=(x-3)/span,dy=(y-3)/span;
        int mx=static_cast<int>(std::lround(a.x+dx*(b.x-a.x)+dy*(c.x-a.x)));
        int my=static_cast<int>(std::lround(a.y+dx*(b.y-a.y)+dy*(c.y-a.y)));
        if (!data.contains(mx,my)) return {};
        grid.black[static_cast<size_t>(y)*dimension+x]=static_cast<uint8_t>(data.at(mx,my));
    }
    return grid;
}
unsigned formatWord(unsigned data) {
    unsigned word=data<<10;
    unsigned ecc=word;
    for (int i=14;i>=10;--i) if (ecc&(1u<<i)) ecc^=0x537u<<(i-10);
    return (word|ecc)^0x5412u;
}
std::optional<unsigned> formatBits(const Mono& m) {
    unsigned a=0,b=0;
    for (int i=0;i<15;++i) {
        bool p=i<6 ? m.at(8,i) : i==6 ? m.at(8,7) : i==7 ? m.at(8,8) :
            i==8 ? m.at(7,8) : m.at(14-i,8);
        bool q=i<8 ? m.at(m.w-1-i,8) : m.at(8,m.w-15+i);
        if (p) a|=1u<<i;
        if (q) b|=1u<<i;
    }
    int distance=4;
    std::optional<unsigned> selected;
    for (unsigned i=0;i<32;++i) {
        auto word=formatWord(i);
        int score=std::min(std::popcount(word^a),std::popcount(word^b));
        if (score<distance) { distance=score; selected=i; }
        else if (score==distance && score<4) selected.reset();
    }
    return selected;
}
bool mask(int x,int y,int k) {
    switch (k) {
    case 0:return (x+y)%2==0;
    case 1:return y%2==0;
    case 2:return x%3==0;
    case 3:return (x+y)%3==0;
    case 4:return (x/3+y/2)%2==0;
    case 5:return (x*y)%2+(x*y)%3==0;
    case 6:return ((x*y)%2+(x*y)%3)%2==0;
    default:return ((x+y)%2+(x*y)%3)%2==0;
    }
}
std::vector<uint8_t> codeWords(const Mono& m,int version,int pattern) {
    int d=m.w;
    const int alignments[11][3]={{},{},{6,18},{6,22},{6,26},{6,30},{6,34},
        {6,22,38},{6,24,42},{6,26,46},{6,28,50}};
    auto reserved=[&](int x,int y) {
        if (x==6 || y==6 || (x<=8 && y<=8) || (x>=d-8 && y<=8) || (x<=8 && y>=d-8)) return true;
        if (version>=7 && ((x<6 && y>=d-11 && y<d-8) || (y<6 && x>=d-11 && x<d-8))) return true;
        int count=version<=1 ? 0 : version<=6 ? 2 : 3;
        for (int i=0;i<count;++i) for (int j=0;j<count;++j) {
            if ((i==0 && (j==0 || j==count-1)) || (j==0 && i==count-1)) continue;
            if (std::abs(x-alignments[version][i])<=2 && std::abs(y-alignments[version][j])<=2) return true;
        }
        return false;
    };
    std::vector<uint8_t> out;
    unsigned word=0,bits=0;
    bool up=true;
    for (int end=d-1;end>0;end-=2) {
        if (end==6) --end;
        for (int row=0;row<d;++row) {
            int y=up ? d-1-row : row;
            for (int x=end;x>end-2;--x) if (!reserved(x,y)) {
                word=(word<<1)|static_cast<unsigned>(m.at(x,y)!=mask(x,y,pattern));
                if (++bits==8) { out.push_back(static_cast<uint8_t>(word)); word=bits=0; }
            }
        }
        up=!up;
    }
    return out;
}

struct Galois {
    std::array<uint8_t,510> exp{};
    std::array<int,256> log{};
    Galois() {
        unsigned x=1;
        for (int i=0;i<255;++i) {
            log[x]=i; exp[i]=exp[i+255]=static_cast<uint8_t>(x);
            x<<=1;
            if (x&256) x^=0x11d;
        }
    }
    uint8_t mul(int x,int y) const { return x && y ? exp[log[x]+log[y]] : 0; }
    uint8_t div(int x,int y) const { return x && y ? exp[log[x]+255-log[y]] : 0; }
};
bool errorCorrect(std::vector<uint8_t>& data,int ecc) {
    static const Galois gf;
    auto syndromes=[&] {
        std::vector<uint8_t> s(ecc);
        for (int i=0;i<ecc;++i) for (auto p:data) s[i]=gf.mul(s[i],gf.exp[i])^p;
        return s;
    };
    auto s=syndromes();
    if (std::none_of(s.begin(),s.end(),[](int p){return p!=0;})) return true;
    std::vector<uint8_t> c(ecc+1),b(ecc+1);
    c[0]=b[0]=1;
    int length=0,shift=1,scale=1;
    for (int i=0;i<ecc;++i) {
        int discrepancy=s[i];
        for (int k=1;k<=length;++k) discrepancy^=gf.mul(c[k],s[i-k]);
        if (!discrepancy) { ++shift; continue; }
        auto before=c;
        auto coef=gf.div(discrepancy,scale);
        for (int k=0;k+shift<=ecc;++k) c[k+shift]^=gf.mul(coef,b[k]);
        if (2*length<=i) { length=i+1-length; b=std::move(before); scale=discrepancy; shift=1; }
        else ++shift;
    }
    if (!length || length>ecc/2) return false;
    std::vector<int> positions,powers;
    for (int i=0;i<static_cast<int>(data.size());++i) {
        int power=static_cast<int>(data.size())-1-i;
        int x=gf.exp[255-power],y=0;
        for (int j=length;j>=0;--j) y=gf.mul(x,y)^c[j];
        if (!y) { positions.push_back(i); powers.push_back(power); }
    }
    if (positions.size()!=static_cast<size_t>(length)) return false;
    std::vector<std::vector<uint8_t>> matrix(length,std::vector<uint8_t>(length+1));
    for (int row=0;row<length;++row) {
        for (int col=0;col<length;++col) matrix[row][col]=gf.exp[(powers[col]*row)%255];
        matrix[row][length]=s[row];
    }
    for (int i=0;i<length;++i) {
        int row=i;
        while (row<length && !matrix[row][i]) ++row;
        if (row==length) return false;
        std::swap(matrix[row],matrix[i]);
        auto coef=matrix[i][i];
        for (auto& value:matrix[i]) value=gf.div(value,coef);
        for (int k=0;k<length;++k) if (k!=i) {
            auto factor=matrix[k][i];
            for (int j=i;j<=length;++j) matrix[k][j]^=gf.mul(factor,matrix[i][j]);
        }
    }
    for (int i=0;i<length;++i) data[positions[i]]^=matrix[i][length];
    s=syndromes();
    return std::none_of(s.begin(),s.end(),[](int p){return p!=0;});
}
std::vector<uint8_t> payload(const std::vector<uint8_t>& words,int version,int level) {
    constexpr int eccSizes[][10]={{10,16,26,18,24,16,18,22,22,26},{7,10,15,20,26,18,20,24,30,18},
        {17,28,22,16,22,28,26,26,24,28},{13,22,18,26,18,24,18,22,20,24}};
    constexpr int blockCounts[][10]={{1,1,1,2,2,4,4,4,5,5},{1,1,1,1,1,2,2,2,2,4},
        {1,1,2,4,4,4,5,6,8,8},{1,1,2,2,4,4,6,6,8,8}};
    int num=blockCounts[level][version-1],ecc=eccSizes[level][version-1];
    int shortLength=static_cast<int>(words.size())/num-ecc;
    if (shortLength<1) return {};
    int larger=static_cast<int>(words.size())%num;
    std::vector<std::vector<uint8_t>> blocks(num);
    std::vector<int> lengths(num);
    for (int i=0;i<num;++i) lengths[i]=shortLength+static_cast<int>(i>=num-larger);
    size_t pos=0;
    for (int i=0;i<=shortLength;++i) for (int j=0;j<num;++j) if (i<lengths[j]) blocks[j].push_back(words[pos++]);
    for (int i=0;i<ecc;++i) for (int j=0;j<num;++j) blocks[j].push_back(words[pos++]);
    if (pos!=words.size()) return {};
    std::vector<uint8_t> output;
    for (int i=0;i<num;++i) {
        if (!errorCorrect(blocks[i],ecc)) return {};
        output.insert(output.end(),blocks[i].begin(),blocks[i].begin()+lengths[i]);
    }
    return output;
}
std::wstring qrText(const std::vector<uint8_t>& bytes,int version) {
    size_t offset=0;
    bool valid=true;
    auto get=[&](int n) {
        unsigned value=0;
        if (offset+n>bytes.size()*8) { valid=false; return value; }
        for (int i=0;i<n;++i,++offset) value=(value<<1)|((bytes[offset/8]>>(7-offset%8))&1u);
        return value;
    };
    constexpr char alphabet[]="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    std::wstring result;
    std::string content;
    int encoding=0;
    auto flush=[&] {
        if (content.empty()) return;
        auto uni=encoding==20 ? std::wstring() : fromUtf8(content);
        if (uni.empty()) {
            auto cp=encoding==20 ? 932u : encoding==29 ? 54936u : 28591u;
            int n=MultiByteToWideChar(cp,0,content.data(),static_cast<int>(content.size()),nullptr,0);
            if (n>0) {
                uni.resize(n);
                MultiByteToWideChar(cp,0,content.data(),static_cast<int>(content.size()),uni.data(),n);
            }
        }
        result+=uni;
        content.clear();
    };
    while (offset+4<=bytes.size()*8 && valid) {
        unsigned mode=get(4);
        if (!mode) break;
        if (mode==7) {
            flush();
            encoding=static_cast<int>(get(8));
            if ((encoding&0xc0)==0x80) encoding=((encoding&0x3f)<<8)|static_cast<int>(get(8));
            else if ((encoding&0xe0)==0xc0) encoding=((encoding&0x1f)<<16)|static_cast<int>(get(16));
        } else if (mode==1) {
            auto n=get(version<10 ? 10 : 12);
            while (n && valid) {
                int digits=static_cast<int>(std::min(n,3u));
                auto code=get(digits==3 ? 10 : digits==2 ? 7 : 4);
                if (code>=(digits==3 ? 1000u : digits==2 ? 100u : 10u)) return {};
                auto s=std::to_string(code);
                content.append(digits-s.size(),'0'); content+=s;
                n-=digits;
            }
        } else if (mode==2) {
            auto n=get(version<10 ? 9 : 11);
            while (n>=2 && valid) {
                auto code=get(11);
                if (code>=45*45) return {};
                content+=alphabet[code/45]; content+=alphabet[code%45]; n-=2;
            }
            if (n) {
                auto code=get(6);
                if (code>=45) return {};
                content+=alphabet[code];
            }
        } else if (mode==4) {
            auto n=get(version<10 ? 8 : 16);
            while (n-- && valid) content+=static_cast<char>(get(8));
        } else if (mode==8) {
            flush();
            int old=encoding;
            encoding=20;
            auto n=get(version<10 ? 8 : 10);
            while (n-- && valid) {
                auto code=get(13);
                auto sjis=((code/0xc0)<<8)|(code%0xc0);
                sjis+=sjis<0x1f00 ? 0x8140 : 0xc140;
                content+=static_cast<char>(sjis>>8);
                content+=static_cast<char>(sjis&255);
            }
            flush();
            encoding=old;
        } else return {};
    }
    flush();
    if (!valid || result.find(L'\0')!=result.npos) return {};
    return result;
}
std::wstring qr(const Mono& image) {
    auto candidates=layouts(finders(image));
    std::vector<std::wstring> values;
    for (const auto& sample:candidates) for (int change:{0,-4,4}) {
        int size=sample.dimension+change;
        int version=(size-17)/4;
        if (version<1 || version>10) continue;
        auto grid=sampleGrid(image,sample,size);
        if (!grid.w) continue;
        auto format=formatBits(grid);
        if (!format) continue;
        auto data=payload(codeWords(grid,version,*format&7),version,(*format>>3)&3);
        if (data.empty()) continue;
        auto text=qrText(data,version);
        if (!text.empty() && std::find(values.begin(),values.end(),text)==values.end()) values.push_back(std::move(text));
    }
    std::wstring merged;
    for (const auto& value:values) {
        if (!merged.empty()) merged+=L"\r\n";
        merged+=value;
    }
    return merged;
}

int digit(std::string_view word,int group) {
    constexpr std::array<std::string_view,10> l={"0001101","0011001","0010011","0111101","0100011",
        "0110001","0101111","0111011","0110111","0001011"};
    constexpr std::array<std::string_view,10> g={"0100111","0110011","0011011","0100001","0011101",
        "0111001","0000101","0010001","0001001","0010111"};
    if (group==1) {
        auto at=std::find(g.begin(),g.end(),word);
        return at==g.end() ? -1 : static_cast<int>(at-g.begin());
    }
    std::string raw(word);
    if (group==2) for (auto& bit:raw) bit=bit=='1' ? '0' : '1';
    auto at=std::find(l.begin(),l.end(),raw);
    return at==l.end() ? -1 : static_cast<int>(at-l.begin());
}
std::wstring eanPattern(std::string_view bits) {
    bool longForm=bits.size()==95;
    int half=longForm ? 6 : 4;
    size_t mid=3+7*half;
    if (!bits.starts_with("101") || !bits.ends_with("101") || bits.substr(mid,5)!="01010") return {};
    constexpr std::array<std::string_view,10> start={"LLLLLL","LLGLGG","LLGGLG","LLGGGL","LGLLGG",
        "LGGLLG","LGGGLL","LGLGLG","LGLGGL","LGGLGL"};
    std::string digits,parity;
    for (int i=0;i<half;++i) {
        auto word=bits.substr(3+i*7,7);
        int n=digit(word,0);
        if (n>=0) parity+='L';
        else if (longForm) { n=digit(word,1); parity+='G'; }
        if (n<0) return {};
        digits+=static_cast<char>('0'+n);
    }
    if (longForm) {
        auto lead=std::find(start.begin(),start.end(),parity);
        if (lead==start.end()) return {};
        digits.insert(digits.begin(),static_cast<char>('0'+(lead-start.begin())));
    }
    for (int i=0;i<half;++i) {
        int n=digit(bits.substr(mid+5+i*7,7),2);
        if (n<0) return {};
        digits+=static_cast<char>('0'+n);
    }
    int sum=0,multiple=1;
    for (auto i=digits.rbegin();i!=digits.rend();++i) { sum+=(*i-'0')*multiple; multiple=4-multiple; }
    return sum%10==0 ? fromUtf8(digits) : L"";
}
std::wstring eanLine(const std::vector<uint8_t>& line) {
    int count=static_cast<int>(line.size());
    for (int i=1;i<count-67;++i) {
        if (!line[i] || line[i-1]) continue;
        int j=i+1;
        while (j<count && line[j]) ++j;
        int k=j;
        while (k<count && !line[k]) ++k;
        int l=k;
        while (l<count && line[l]) ++l;
        double unit=(l-i)/3.0;
        if (std::abs(j-i-unit)>unit*0.55 || std::abs(k-j-unit)>unit*0.55 ||
            std::abs(l-k-unit)>unit*0.55 || unit<0.9) continue;
        for (int modules:{95,67}) for (int offset:{0,-1,1,-2,2}) {
            double adjusted=unit*(1+offset*0.0045);
            if (i+(modules-0.5)*adjusted>=count) continue;
            std::string bits;
            for (int m=0;m<modules;++m) bits+=line[static_cast<int>(i+(m+0.5)*adjusted)] ? '1' : '0';
            if (auto code=eanPattern(bits);!code.empty()) return code;
        }
    }
    return {};
}
std::wstring ean(const Mono& image) {
    for (bool vertical:{false,true}) {
        int along=vertical ? image.h : image.w;
        int across=vertical ? image.w : image.h;
        if (along<67) continue;
        std::vector<uint8_t> line(along);
        for (int sample=1;sample<=11;++sample) {
            int anchor=across*sample/12;
            for (int i=0;i<along;++i) line[i]=static_cast<uint8_t>(vertical ? image.at(anchor,i) : image.at(i,anchor));
            if (auto result=eanLine(line);!result.empty()) return result;
            std::reverse(line.begin(),line.end());
            if (auto result=eanLine(line);!result.empty()) return result;
        }
    }
    return {};
}
}
std::wstring recognizeCode(const Image& image) {
    if (image.width()<21 || image.height()<21) return {};
    auto mono=threshold(image);
    if (auto result=qr(mono);!result.empty()) return result;
    if (auto result=ean(mono);!result.empty()) return result;
    for (auto& px:mono.black) px^=1;
    if (auto result=qr(mono);!result.empty()) return result;
    return ean(mono);
}
}
