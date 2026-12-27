"""Build local overrides from the user's recompiled US image."""
from pathlib import Path
import sys,re
source,output=map(Path,sys.argv[1:])
# Physics character records are 80 bytes each. Redirect all direct references,
# including overlapping recompiler entry points, to the same aligned block.
bounds={0xdb55e,0xdb58e,0xdbc03,0xdf41c,0xdf635,0xe0bd5,0xe0c56,0x1df45c,0x1e689f}
seen=set()
sceneRefs=0
out=['''#include "cpu/x86_ops.h"
@DECL@
#include "x86_recomp_shared.h"
#include "kernel/memory.h"
#include "game/coop.h"
extern uint32_t coopBrainExtension();
extern bool retiredCoopProp(uint32_t);
extern bool coopAimAtPeer(uint32_t);
extern bool coopPlayerHit(uint32_t,uint32_t);
static unsigned brainCount(){return coopBrainExtension()?64u:16u;}
static uint32_t brainDelta(uint32_t offset,uint32_t manager){
    if(offset<0x1fe00u) return offset;
    auto ext=coopBrainExtension();
    return ext?ext-manager-0x2b00u+offset-0x1fe00u:offset;
}
// 166 scene entries originally included 20 character slots. Reserve the
// same non-character budget with 84 characters. IDs must fit in a byte.
static constexpr unsigned sceneSlots=166+(84-20);
static_assert(sceneSlots<256);
static uint32_t sceneOwners() {
    static uint32_t owners=mem::AllocSystem(sceneSlots*4,128);
    return owners;
}
static uint32_t characterOffset;
static uint32_t poseOffset(uint32_t m) {
    static uint32_t order=mem::AllocSystem(84*8,128);
    return coop::enabled()?order-m:0x78a0u;
}
static unsigned characterCount() { return coop::enabled()?84u:20u; }
''']
for part in (23,40,41,42,43,44,45,46,47,48,49,50,51,52):
    text=(source/f'x86_recomp.{part}.cpp').read_text()
    for match in re.finditer(r'X86_FUNC\(__imp__sub_(\w+)\) \{.*?\n\}',text,re.S):
        name=match[1]
        lines=match[0].splitlines()
        changed=False
        for i,line in enumerate(lines):
            if not line.startswith('\t// '):continue
            addr=int(line.split()[1],16)
            op=lines[i+1]
            # Never let x86 shift-count wrapping set or clear a different
            # NPC's bit in legacy 16-bit squad masks.
            if ' shl ' in line and ', cl' in line and any(
                'mov ecx, [' in prev and '+0x1F04]' in prev
                for prev in lines[max(0,i-10):i]):
                reg='ctx.'+line.split()[3].rstrip(',')
                op+=f'\n    if (ctx.ecx>=16 && coopBrainExtension()) {reg}=0;'
            elif addr in (0x1ef403,0x1ef43e,0x1ef634):
                # Weapon safety blocks even pulling the trigger over an ally.
                reg={0x1ef403:"esi",0x1ef43e:"edx",0x1ef634:"ecx"}[addr]
                assert f'ctx.{reg} =' in op and 'ctx.eax + 0x39Cu' in op
                op+=f'\n    if(coopAimAtPeer(ctx.eax)) ctx.{reg}=1;'
            elif addr==0x1d8a69:
                # Preserve native hit location, weapon damage and death handling.
                assert 'goto loc_001D8A71' in op
                op=op.replace('cb)', 'cb || coopPlayerHit(ctx.eax,X86_MEM32(ctx.esi+0x24u)))')
            elif addr in (0x18317d,0x18c981,0x190d2d,0x197f84,0x197fcf,0x198012,0x1a2243,0x1a22c8,0x1abd3d,0x1ae862,0x1c44a5,0x1c4844):
                assert '0x10u' in op,line
                op='brainCount()'.join(op.rsplit('0x10u',1))
            elif addr in (0x183198,0x18c9e9,0x190d9b,0x197fa5,0x197fe5,0x198033,0x1a22a0,0x1a2323,0x1abd9a,0x1ae8b0,0x1c4530):
                reg='ctx.'+line.split()[3].rstrip(',')
                op+=f'\n    if (uint32_t ext=coopBrainExtension()) {{ uint32_t field={reg}-X86_MEM32(0x2d1988u)-0x22900u; if(field<0x1fe0u) {reg}=ext+field; }}'
            elif addr in (0x1ab955,0x1ad091,0x1ad172,0x1add53,0x1b3d8c):
                op=op.replace('0x1FE00u','(brainCount()*0x1FE0u)')
            elif addr in (0x1ab930,0x1ab93b,0x1ad060,0x1ad06e,0x1ad079,0x1ad140,0x1ad14e,0x1ad159,0x1add05,0x1add10,0x1add21,0x1b3d66,0x1c47f9,0x1c4802,0x1addfe,0x1ade05):
                index,manager=re.search(r'\[(e\w+)\+(e\w+)\*1',line).groups()
                ref=f'ctx.{index} + ctx.{manager}'
                assert ref in op,(line,op)
                op=op.replace(ref,f'brainDelta(ctx.{index},ctx.{manager}) + ctx.{manager}')
            elif addr==0x1ade54:
                op=op.replace('0x8000000Fu','(0x80000000u|(brainCount()-1u))')
            elif 0x1cca60<=addr<=0x1ccc98 and re.search(r'0x(78A0|78A4|7898)u',op):
                off=re.search(r'0x(78A0|78A4|7898)u',op)[0]
                op=op.replace(off,f'(poseOffset(ctx.esi)+({int(off[:-1],16)-0x78a0}))')
            elif addr==0x1ae766:
                op=op.replace('0x10u','67u')
            elif addr==0x197c02:
                op=op.replace('0x40u','268u')
            elif addr==0xe0820:
                # Reject before reserving a physics record. Match the native
                # no-slot return (AL=false, ret 12) without touching the prop.
                op="""    if(coop::enabled() && retiredCoopProp(X86_MEM32(ctx.esp+8))) {
                    ctx.eax&=0xffffff00u;
                    ctx.esp+=16;
                    return;
                }
""" +op
            elif addr==0xdf6fb:
                # Startup precedes menu selection. Reserve storage before both
                # size queries. The solo character limit stays at 20.
                op="""    { constexpr unsigned count=sceneSlots;
                    X86_MEM32(0x562f64u)=count;
                    X86_MEM32(0x562f68u)=count;
                    X86_MEM32(0x562f70u)=count; }
""" +op
            elif addr==0xdd371:
                op=op.replace('0xA6u','sceneSlots')
            elif '0x2ED418u' in op:
                sceneRefs+=1
                op=op.replace('0x2ED418u','sceneOwners()')
            elif addr in bounds:
                seen.add(addr)
                assert '0x14u' in op,line
                op=op.replace('0x14u','84u' if addr==0xdf635 else 'characterCount()')
            elif addr in (0xdb552,0xdb582,0xdb596,0xdb5a4,0xdbbe8,0xdbbf4,0xdbc52,0xdf410,0xdf493,0xdf4a1,0xdf586,0xdf629,0xe0b4d,0xe0b53,0xe0c32,0xe0c40,0x1df450,0x1e6893):
                off=re.search(r'0x(2320|235C|2354|2960)u',op)[0]
                delta=84*80 if off=='0x2960u' else int(off[:-1],16)-0x2320
                op=op.replace(off,f'(characterOffset+{delta}u)')
                if addr==0xdf586:
                    op='''    { static uint32_t pool=mem::AllocSystem(84*81,128);
                    characterOffset=pool-ctx.ebx; }
''' +op
            else:continue
            lines[i+1]=op
            changed=True
        if changed:
            lines[0]=lines[0].replace('__imp__','coop_' if name=='001EEFD0' else '')
            out.append('\n'.join(lines))
assert sceneRefs==17,sceneRefs
assert seen==bounds and len(out)==78,(seen,len(out))
out[0]=out[0].replace('@DECL@','\n'.join(f.split('{')[0]+';' for f in out[1:]))
print('\n'.join(out)+'\n')
