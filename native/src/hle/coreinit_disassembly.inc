// SPDX-License-Identifier: MPL-2.0
// Guest diagnostics. Decode big-endian Cafe PowerPC words without executing
// them. Unknown encodings fail the single-instruction query. A range still
// prints the raw word so a diagnostic never loses its original addresses.
namespace cafe_disassembly {
struct Line {
    char text[256]{};
    bool branch=false;
    uint32_t target=0;
    bool write(const char* mnemonic) {
        return std::snprintf(text,sizeof(text),"%s",mnemonic)>0;
    }
    template<class... A> bool write(const char* fmt, A... args) {
        const auto n=std::snprintf(text,sizeof(text),fmt,args...);
        return n>0 && unsigned(n)<sizeof(text);
    }
    bool decode(uint32_t pc,uint32_t w) {
        const unsigned op=w>>26, d=(w>>21)&31, a=(w>>16)&31, b=(w>>11)&31;
        const unsigned xo=(w>>1)&1023, fc=(w>>6)&31;
        const int imm=int16_t(w);
        const char* dot=(w&1)?".":"";
        switch (w) {
            case 0x60000000: return write("nop");
            case 0x4e800020: return write("blr");
            case 0x4e800420: return write("bctr");
            case 0x4e800421: return write("bctrl");
            case 0x44000002: return write("sc");
            case 0x7c0004ac: return write("sync");
            case 0x4c00012c: return write("isync");
            case 0x7c0006ac: return write("eieio");
        }
        if (op>=32 && op<=55) {
            constexpr const char* ops[]={"lwz","lwzu","lbz","lbzu","stw","stwu","stb","stbu",
                "lhz","lhzu","lha","lhau","sth","sthu","lmw","stmw",
                "lfs","lfsu","lfd","lfdu","stfs","stfsu","stfd","stfdu"};
            return write("%s %c%u, %d(r%u)",ops[op-32],op>=48?'f':'r',d,imm,a);
        }
        if (op>=24 && op<=29) {
            constexpr const char* ops[]={"ori","oris","xori","xoris","andi.","andis."};
            return write("%s r%u, r%u, 0x%04X",ops[op-24],a,d,w&65535);
        }
        switch (op) {
            case 7: case 8: case 12: case 13: case 14: case 15: {
                if (!a && op>=14) return write("%s r%u, %d",op==15?"lis":"li",d,imm);
                const char* name=op==7?"mulli":op==8?"subfic":op==12?"addic":
                    op==13?"addic.":op==14?"addi":"addis";
                return write("%s r%u, r%u, %d",name,d,a,imm);
            }
            case 10: case 11:
                if (d&3) return false;
                if (op==10) return write("cmplwi cr%u, r%u, %u",d>>2,a,w&65535);
                return write("cmpwi cr%u, r%u, %d",d>>2,a,imm);
            case 16: case 18: {
                const uint32_t mask=op==18?0x03fffffc:0xfffc, sign=op==18?0x02000000:0x8000;
                branch=true;
                target=((w&mask)^sign)-sign+((w&2)?0:pc);
                const char* link=(w&1)?"l":"", *absolute=(w&2)?"a":"";
                if (op==18) return write("b%s%s 0x%08X",link,absolute,target);
                return write("bc%s%s %u, %u, 0x%08X",link,absolute,d,a,target);
            }
            case 19:
                if (xo==16 || xo==528) return write("%s%s %u, %u",xo==16?"bclr":"bcctr",(w&1)?"l":"",d,a);
                return false;
            case 20: case 21: case 23:
                return write("%s%s r%u, r%u, %s%u, %u, %u",op==20?"rlwimi":op==21?"rlwinm":"rlwnm",
                             dot,a,d,op==23?"r":"",b,fc,xo&31);
            case 56: case 57: case 60: case 61:
                return write("psq_%s%s f%u, %d(r%u), %u, %u",op>=60?"st":"l",(op&1)?"u":"",
                             d,int((w&4095)^2048)-2048,a,(w>>15)&1,(w>>12)&7);
        }
        if (op==31) {
            if (!(w&1) && (xo==339 || xo==467)) {
                const unsigned spr=a+(b<<5);
                const char* reg=spr==8?"lr":spr==9?"ctr":spr==1?"xer":nullptr;
                if (reg) return write("%s%s r%u",xo==339?"mf":"mt",reg,d);
                return xo==339?write("mfspr r%u, %u",d,spr):write("mtspr %u, r%u",spr,d);
            }
            if ((xo==0 || xo==32) && !(w&1) && !(d&3))
                return write("%s cr%u, r%u, r%u",xo?"cmplw":"cmpw",d>>2,a,b);
            if (xo==444 && d==b) return write("mr%s r%u, r%u",dot,a,d);
            if (xo==824) return write("srawi%s r%u, r%u, %u",dot,a,d,b);
            if (xo==104 && !b) return write("neg%s r%u, r%u",dot,d,a);
            if (xo==26 || xo==922 || xo==954)
                return !b && write("%s%s r%u, r%u",xo==26?"cntlzw":xo==922?"extsh":"extsb",dot,a,d);
            struct Op { unsigned code; const char* name; };
            constexpr Op arithmetic[]={{8,"subfc"},{10,"addc"},{11,"mulhwu"},{40,"subf"},{75,"mulhw"},
                {136,"subfe"},{138,"adde"},{235,"mullw"},{266,"add"},{459,"divwu"},{491,"divw"}};
            for (auto item:arithmetic) if (xo==item.code)
                return write("%s%s r%u, r%u, r%u",item.name,dot,d,a,b);
            constexpr Op logic[]={{24,"slw"},{28,"and"},{60,"andc"},{124,"nor"},{284,"eqv"},
                {316,"xor"},{412,"orc"},{444,"or"},{476,"nand"},{536,"srw"},{792,"sraw"}};
            for (auto item:logic) if (xo==item.code)
                return write("%s%s r%u, r%u, r%u",item.name,dot,a,d,b);
            constexpr Op indexed[]={{20,"lwarx"},{23,"lwzx"},{55,"lwzux"},{87,"lbzx"},{119,"lbzux"},
                {150,"stwcx."},{151,"stwx"},{183,"stwux"},{215,"stbx"},{247,"stbux"},{279,"lhzx"},
                {311,"lhzux"},{343,"lhax"},{375,"lhaux"},{407,"sthx"},{439,"sthux"},{534,"lwbrx"},
                {662,"stwbrx"},{790,"lhbrx"},{918,"sthbrx"}};
            for (auto item:indexed) if (xo==item.code && (w&1)==unsigned(xo==150))
                return write("%s r%u, r%u, r%u",item.name,d,a,b);
        }
        if (op==59 || op==63 || op==4) {
            if (op==63 && !a && (xo==40 || xo==72 || xo==264 || xo==12 || xo==15))
                return write("%s%s f%u, f%u",xo==40?"fneg":xo==72?"fmr":xo==264?"fabs":
                             xo==12?"frsp":"fctiwz",dot,d,b);
            const char* prefix=op==4?"ps_":"f", *suffix=op==59?"s":"";
            const unsigned sub=xo&31;
            if ((sub==18 || sub==20 || sub==21) && !fc)
                return write("%s%s%s%s f%u, f%u, f%u",prefix,sub==18?"div":sub==20?"sub":"add",suffix,dot,d,a,b);
            if (sub==25 && !b) return write("%smul%s%s f%u, f%u, f%u",prefix,suffix,dot,d,a,fc);
            if (sub>=28) {
                constexpr const char* opnames[]={"msub","madd","nmsub","nmadd"};
                return write("%s%s%s%s f%u, f%u, f%u, f%u",prefix,opnames[sub-28],suffix,dot,d,a,fc,b);
            }
        }
        return false;
    }
};

// The callbacks receive only guest pointers. Keep formatting strings separate
// from symbol names, which may contain percent signs.
struct Frame {
    Cpu* cpu;
    uint32_t sp, pc, base=0;
    explicit Frame(Cpu* c):cpu(c),sp(c->r[1]),pc(c->pc) {
        uint32_t bottom=0,top=0;
        if (!threads::current_stack_bounds(c,bottom,top) || uint64_t(bottom)+0x300>sp ||
            sp>top || !cafe_sync::mapped(sp-0x300,0x300)) return;
        c->r[1]=sp-0x280;
        st32(c->r[1],sp);
        base=c->r[1]+0x40;
    }
    ~Frame() { cpu->r[1]=sp; cpu->pc=pc; }
    void symbol(Line& line,uint32_t fn) {
        if (!base || !line.branch || !fn || (fn&3) || !dispatch::lookup(fn)) return;
        const auto p=base+16;
        std::memset(mem::ptr(p),0,128);
        const auto addr=guest_call(cpu,fn,{line.target,p,128});
        if (!ld8(p) || !std::memchr(mem::ptr(p),0,128) || addr>line.target) return;
        const auto offset=std::strlen(line.text);
        const auto* name=reinterpret_cast<const char*>(mem::ptr(p));
        if (line.target==addr) std::snprintf(line.text+offset,sizeof(line.text)-offset," <%s>",name);
        else std::snprintf(line.text+offset,sizeof(line.text)-offset," <%s+0x%X>",name,line.target-addr);
    }
    void print(uint32_t fn,uint32_t addr,uint32_t word,const Line& line) {
        std::memcpy(mem::ptr(base),"%s",3);
        std::snprintf(reinterpret_cast<char*>(mem::ptr(base+0x100)),0x140,"%08X: %08X  %s\n",addr,word,line.text);
        guest_call(cpu,fn,{base,base+0x100});
    }
};
}
HLE(coreinit, DisassemblePPCOpcode) {
    const auto p=arg(c,0), dst=arg(c,1), size=arg(c,2), symbol=arg(c,3);
    if ((p&3) || !cafe_sync::mapped(p,4) || !size || !cafe_sync::mapped(dst,size) || arg(c,4))
        return ret(c,0);
    cafe_disassembly::Line line;
    if (!line.decode(p,ld32(p))) return ret(c,0);
    if (symbol && line.branch) {
        cafe_disassembly::Frame frame(c);
        frame.symbol(line,symbol);
    }
    const auto n=std::strlen(line.text);
    if (n>=size) return ret(c,0);
    std::memcpy(mem::ptr(dst),line.text,n+1);
    ret(c,1);
}
HLE(coreinit, DisassemblePPCRange) {
    const auto start=arg(c,0), end=arg(c,1), print=arg(c,2), symbol=arg(c,3);
    if (((start|end|print)&3) || end<=start || end-start>0x10000 || arg(c,4) ||
        !cafe_sync::mapped(start,end-start) || !print || !dispatch::lookup(print)) return;
    cafe_disassembly::Frame frame(c);
    if (!frame.base) return;
    for (auto p=start;p<end;p+=4) {
        cafe_disassembly::Line line;
        const auto word=ld32(p);
        if (!line.decode(p,word)) line.write(".long 0x%08X",word);
        else frame.symbol(line,symbol);
        frame.print(print,p,word,line);
    }
}
