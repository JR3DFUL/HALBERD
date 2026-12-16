// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// n_aspMain, the game's audio microcode, run by an interpreter.
//
// The microcode is RSP code in the ROM (0x39E30, 0xC60 bytes, loaded at
// IMEM 0x080; see rsp/aspMain.toml). RSPRecomp would translate it to C++
// ahead of time, which needs a compiler; this runs the same instructions
// with the same meaning instead, so the program needs nothing but the
// player's ROM. Each instruction does exactly what RSPRecomp's translation
// of it does (N64Recomp/RSPRecomp/src/rsp_recomp.cpp at the pinned commit),
// and the vector unit is librecomp's own (rsp_vu_impl.hpp), the code
// RSPRecomp's output calls. Decoding uses rabbitizer, as RSPRecomp does.
//
// An audio task runs some tens of thousands of instructions once per frame;
// interpreting them costs well under a millisecond.

#include <array>
#include <cstdio>
#include <cstring>
#include <vector>

#include "rabbitizer.hpp"
// rabbitizer's common/Utils.h defines CONST and UNUSED, which Windows.h
// (pulled in by the runtime's headers below) defines differently.
#undef CONST
#undef UNUSED

#include "librecomp/rsp.hpp"
#include "librecomp/rsp_vu_impl.hpp"

#include "halberd.hpp"

namespace {

namespace InstrId = rabbitizer::InstrId;

constexpr uint32_t kTextRomOffset = 0x39E30;
constexpr uint32_t kTextSize = 0xC60;
constexpr uint32_t kTextImem = 0x1080;  // RSP addresses: IMEM is 0x1000..0x1FFF

struct Op {
    InstrId::UniqueId id = InstrId::UniqueId::rsp_INVALID;
    uint8_t rs = 0, rt = 0, rd = 0, sa = 0;
    uint8_t vd = 0, vs = 0, vt = 0, e = 0, de = 0;
    uint16_t imm = 0;
    uint16_t target = 0;  // branches and j/jal: RSP address
    bool is_branch = false;
};

std::vector<Op> g_ops;  // one per instruction from kTextImem
bool g_loaded = false;

// The element RSPRecomp passes as the template argument.
uint8_t rsp_element(const rabbitizer::InstructionRsp& instr) {
    if (instr.hasOperand(rabbitizer::OperandType::rsp_vt_elementhigh)) {
        return instr.GetRsp_elementhigh();
    }
    if (instr.hasOperand(rabbitizer::OperandType::rsp_vt_elementlow) ||
        instr.hasOperand(rabbitizer::OperandType::rsp_vs_index)) {
        return instr.GetRsp_elementlow();
    }
    return 0;
}

struct Machine {
    uint32_t r[32] = {};
    uint32_t dma_mem_address = 0;
    uint32_t dma_dram_address = 0;
    RSP rsp{};
};

enum class Step { Next, Broke, Error };

// One non-branch instruction. RSPRecomp's translation, case by case.
Step execute(Machine& m, uint8_t* rdram, const Op& op, uint32_t pc) {
    uint32_t* r = m.r;
    RSP& rsp = m.rsp;
    const uint32_t rs = r[op.rs];
    const uint32_t rt = r[op.rt];
    const int32_t simm = static_cast<int16_t>(op.imm);
    const uint32_t uimm = op.imm;
    const int8_t imm7 = static_cast<int8_t>(static_cast<int8_t>(op.imm << 1) >> 1);
    auto& vd = rsp.vpu.r[op.vd];
    auto& vs = rsp.vpu.r[op.vs];
    auto& vt = rsp.vpu.r[op.vt];

    switch (op.id) {
        case InstrId::UniqueId::rsp_nop:
            break;
        // Arithmetic
        case InstrId::UniqueId::rsp_lui: r[op.rt] = static_cast<uint32_t>(static_cast<int32_t>(uimm << 16)); break;
        case InstrId::UniqueId::rsp_add:
        case InstrId::UniqueId::rsp_addu:
            if (op.rd != 0) r[op.rd] = static_cast<uint32_t>(RSP_ADD32(rs, rt));
            break;
        case InstrId::UniqueId::rsp_negu:
        case InstrId::UniqueId::rsp_sub:
        case InstrId::UniqueId::rsp_subu: r[op.rd] = static_cast<uint32_t>(RSP_SUB32(rs, rt)); break;
        case InstrId::UniqueId::rsp_addi:
        case InstrId::UniqueId::rsp_addiu: r[op.rt] = static_cast<uint32_t>(RSP_ADD32(rs, simm)); break;
        case InstrId::UniqueId::rsp_and:
            if (op.rd != 0) r[op.rd] = rs & rt;
            break;
        case InstrId::UniqueId::rsp_andi: r[op.rt] = rs & uimm; break;
        case InstrId::UniqueId::rsp_move:  // or/addu rd, rs, $zero
        case InstrId::UniqueId::rsp_or: r[op.rd] = rs | rt; break;
        case InstrId::UniqueId::rsp_ori: r[op.rt] = rs | uimm; break;
        case InstrId::UniqueId::rsp_not:  // nor rd, rs, $zero
        case InstrId::UniqueId::rsp_nor: r[op.rd] = ~(rs | rt); break;
        case InstrId::UniqueId::rsp_xor: r[op.rd] = rs ^ rt; break;
        case InstrId::UniqueId::rsp_xori: r[op.rt] = rs ^ uimm; break;
        case InstrId::UniqueId::rsp_sll: r[op.rd] = static_cast<uint32_t>(rt << op.sa); break;
        case InstrId::UniqueId::rsp_sllv: r[op.rd] = static_cast<uint32_t>(rt << (rs & 31)); break;
        case InstrId::UniqueId::rsp_sra: r[op.rd] = static_cast<uint32_t>(static_cast<int32_t>(rt) >> op.sa); break;
        case InstrId::UniqueId::rsp_srav:
            r[op.rd] = static_cast<uint32_t>(static_cast<int32_t>(rt) >> (rs & 31));
            break;
        case InstrId::UniqueId::rsp_srl: r[op.rd] = rt >> op.sa; break;
        case InstrId::UniqueId::rsp_srlv: r[op.rd] = rt >> (rs & 31); break;
        case InstrId::UniqueId::rsp_slt: r[op.rd] = static_cast<int32_t>(rs) < static_cast<int32_t>(rt) ? 1 : 0; break;
        case InstrId::UniqueId::rsp_slti: r[op.rt] = static_cast<int32_t>(rs) < simm ? 1 : 0; break;
        case InstrId::UniqueId::rsp_sltu: r[op.rd] = rs < rt ? 1 : 0; break;
        case InstrId::UniqueId::rsp_sltiu: r[op.rt] = rs < static_cast<uint32_t>(simm) ? 1 : 0; break;
        // Loads and stores (DMEM)
        case InstrId::UniqueId::rsp_lw: r[op.rt] = RSP_MEM_W_LOAD(simm, rs); break;
        case InstrId::UniqueId::rsp_lh: r[op.rt] = RSP_MEM_H_LOAD(simm, rs); break;
        case InstrId::UniqueId::rsp_lb: r[op.rt] = static_cast<uint32_t>(static_cast<int32_t>(RSP_MEM_B(simm, rs))); break;
        case InstrId::UniqueId::rsp_lhu: r[op.rt] = RSP_MEM_HU_LOAD(simm, rs); break;
        case InstrId::UniqueId::rsp_lbu: r[op.rt] = RSP_MEM_BU(simm, rs); break;
        case InstrId::UniqueId::rsp_sw: RSP_MEM_W_STORE(simm, rs, rt); break;
        case InstrId::UniqueId::rsp_sh: RSP_MEM_H_STORE(simm, rs, rt); break;
        case InstrId::UniqueId::rsp_sb: RSP_MEM_B(simm, rs) = static_cast<int8_t>(rt); break;
        case InstrId::UniqueId::rsp_break: return Step::Broke;
        // System control: what RSPRecomp assumes (DMAs finish at once, no
        // flags set, the semaphore always free).
        case InstrId::UniqueId::rsp_mfc0:
            switch (op.rd) {
                case 4:   // SP_STATUS
                case 5:   // SP_DMA_FULL
                case 6:   // SP_DMA_BUSY
                case 7:   // SP_SEMAPHORE
                case 11:  // DPC_STATUS
                    r[op.rt] = 0;
                    break;
                default:
                    fprintf(stderr, "[halberd] RSP: unhandled mfc0 $%u at 0x%04X\n", op.rd, pc);
                    return Step::Error;
            }
            break;
        case InstrId::UniqueId::rsp_mtc0:
            switch (op.rd) {
                case 7:  // SP_SEMAPHORE
                case 4:  // SP_STATUS
                    break;
                case 1: m.dma_dram_address = rt; break;
                case 0: m.dma_mem_address = rt; break;
                case 2: dma_rdram_to_dmem(rdram, m.dma_mem_address, m.dma_dram_address, rt); break;
                case 3: dma_dmem_to_rdram(rdram, m.dma_mem_address, m.dma_dram_address, rt); break;
                default:
                    fprintf(stderr, "[halberd] RSP: unhandled mtc0 $%u at 0x%04X\n", op.rd, pc);
                    return Step::Error;
            }
            break;
        // Vector unit: the element is a template argument.
#define VLS_CASE(LOWER, UPPER)                                    \
    case InstrId::UniqueId::rsp_##LOWER: {                        \
        auto call = [&]<int E>() { rsp.UPPER<E>(vt, rs, imm7); }; \
        E16_LAMBDA(call)                                          \
        break;                                                    \
    }
#define E16_LAMBDA(F)                                  \
    switch (op.e & 15) {                               \
        case 0: F.template operator()<0>(); break;     \
        case 1: F.template operator()<1>(); break;     \
        case 2: F.template operator()<2>(); break;     \
        case 3: F.template operator()<3>(); break;     \
        case 4: F.template operator()<4>(); break;     \
        case 5: F.template operator()<5>(); break;     \
        case 6: F.template operator()<6>(); break;     \
        case 7: F.template operator()<7>(); break;     \
        case 8: F.template operator()<8>(); break;     \
        case 9: F.template operator()<9>(); break;     \
        case 10: F.template operator()<10>(); break;   \
        case 11: F.template operator()<11>(); break;   \
        case 12: F.template operator()<12>(); break;   \
        case 13: F.template operator()<13>(); break;   \
        case 14: F.template operator()<14>(); break;   \
        case 15: F.template operator()<15>(); break;   \
    }
        VLS_CASE(lbv, LBV)
        VLS_CASE(ldv, LDV)
        VLS_CASE(lfv, LFV)
        VLS_CASE(lhv, LHV)
        VLS_CASE(llv, LLV)
        VLS_CASE(lpv, LPV)
        VLS_CASE(lqv, LQV)
        VLS_CASE(lrv, LRV)
        VLS_CASE(lsv, LSV)
        VLS_CASE(luv, LUV)
        VLS_CASE(sbv, SBV)
        VLS_CASE(sdv, SDV)
        VLS_CASE(sfv, SFV)
        VLS_CASE(shv, SHV)
        VLS_CASE(slv, SLV)
        VLS_CASE(spv, SPV)
        VLS_CASE(sqv, SQV)
        VLS_CASE(srv, SRV)
        VLS_CASE(ssv, SSV)
        VLS_CASE(suv, SUV)
        VLS_CASE(swv, SWV)
#define VLS_INDEX_CASE(LOWER, UPPER)                                   \
    case InstrId::UniqueId::rsp_##LOWER: {                             \
        auto call = [&]<int E>() { rsp.UPPER<E>(op.vt, rs, imm7); };   \
        E16_LAMBDA(call)                                               \
        break;                                                         \
    }
        VLS_INDEX_CASE(ltv, LTV)
        VLS_INDEX_CASE(stv, STV)
#define VOP_CASE(LOWER, UPPER)                                    \
    case InstrId::UniqueId::rsp_##LOWER: {                        \
        auto call = [&]<int E>() { rsp.UPPER<E>(vd, vs, vt); };   \
        E16_LAMBDA(call)                                          \
        break;                                                    \
    }
        VOP_CASE(vabs, VABS)
        VOP_CASE(vadd, VADD)
        VOP_CASE(vaddc, VADDC)
        VOP_CASE(vand, VAND)
        VOP_CASE(vch, VCH)
        VOP_CASE(vcl, VCL)
        VOP_CASE(vcr, VCR)
        VOP_CASE(veq, VEQ)
        VOP_CASE(vge, VGE)
        VOP_CASE(vlt, VLT)
        VOP_CASE(vmacf, VMACF)
        VOP_CASE(vmacu, VMACU)
        VOP_CASE(vmadh, VMADH)
        VOP_CASE(vmadl, VMADL)
        VOP_CASE(vmadm, VMADM)
        VOP_CASE(vmadn, VMADN)
        VOP_CASE(vmrg, VMRG)
        VOP_CASE(vmudh, VMUDH)
        VOP_CASE(vmudl, VMUDL)
        VOP_CASE(vmudm, VMUDM)
        VOP_CASE(vmudn, VMUDN)
        VOP_CASE(vne, VNE)
        VOP_CASE(vnor, VNOR)
        VOP_CASE(vnxor, VNXOR)
        VOP_CASE(vor, VOR)
        VOP_CASE(vsub, VSUB)
        VOP_CASE(vsubc, VSUBC)
        VOP_CASE(vmulf, VMULF)
        VOP_CASE(vmulu, VMULU)
        VOP_CASE(vmulq, VMULQ)
        VOP_CASE(vnand, VNAND)
        VOP_CASE(vxor, VXOR)
        case InstrId::UniqueId::rsp_vsar: {
            auto call = [&]<int E>() { rsp.VSAR<E>(vd, vs); };
            E16_LAMBDA(call)
            break;
        }
        case InstrId::UniqueId::rsp_vmacq: rsp.VMACQ(vd); break;
        case InstrId::UniqueId::rsp_vnop: break;
#define VOP_INDEX_CASE(LOWER, UPPER)                                  \
    case InstrId::UniqueId::rsp_##LOWER: {                            \
        auto call = [&]<int E>() { rsp.UPPER<E>(vd, op.vs, vt); };    \
        E16_LAMBDA(call)                                              \
        break;                                                        \
    }
        VOP_INDEX_CASE(vrndn, VRNDN)
        VOP_INDEX_CASE(vrndp, VRNDP)
#define VOP_DE_CASE(LOWER, UPPER)                                     \
    case InstrId::UniqueId::rsp_##LOWER: {                            \
        auto call = [&]<int E>() { rsp.UPPER<E>(vd, op.de, vt); };    \
        E16_LAMBDA(call)                                              \
        break;                                                        \
    }
        VOP_DE_CASE(vmov, VMOV)
        VOP_DE_CASE(vrcp, VRCP)
        VOP_DE_CASE(vrcpl, VRCPL)
        VOP_DE_CASE(vrcph, VRCPH)
        VOP_DE_CASE(vrsq, VRSQ)
        VOP_DE_CASE(vrsql, VRSQL)
        VOP_DE_CASE(vrsqh, VRSQH)
        case InstrId::UniqueId::rsp_mfc2: {
            auto call = [&]<int E>() { rsp.MFC2<E>(r[op.rt], vs); };
            E16_LAMBDA(call)
            break;
        }
        case InstrId::UniqueId::rsp_mtc2: {
            auto call = [&]<int E>() { rsp.MTC2<E>(rt, vs); };
            E16_LAMBDA(call)
            break;
        }
        default:
            fprintf(stderr, "[halberd] RSP: unhandled instruction (id %d) at 0x%04X\n", static_cast<int>(op.id), pc);
            return Step::Error;
    }
    r[0] = 0;
    return Step::Next;
}

bool is_control(InstrId::UniqueId id) {
    switch (id) {
        case InstrId::UniqueId::rsp_j:
        case InstrId::UniqueId::rsp_b:
        case InstrId::UniqueId::rsp_jal:
        case InstrId::UniqueId::rsp_jr:
        case InstrId::UniqueId::rsp_jalr:
        case InstrId::UniqueId::rsp_bal:
        case InstrId::UniqueId::rsp_beq:
        case InstrId::UniqueId::rsp_beqz:
        case InstrId::UniqueId::rsp_bne:
        case InstrId::UniqueId::rsp_bnez:
        case InstrId::UniqueId::rsp_bgez:
        case InstrId::UniqueId::rsp_bgtz:
        case InstrId::UniqueId::rsp_blez:
        case InstrId::UniqueId::rsp_bltz:
            return true;
        default:
            return false;
    }
}

const Op* fetch(uint32_t pc) {
    if (pc < kTextImem || ((pc - kTextImem) >> 2) >= g_ops.size() || (pc & 3) != 0) {
        return nullptr;
    }
    return &g_ops[(pc - kTextImem) >> 2];
}

} // namespace

bool halberd::rsp_audio_load(const std::vector<uint8_t>& rom) {
    if (rom.size() < kTextRomOffset + kTextSize) {
        return false;
    }
    g_ops.clear();
    g_ops.reserve(kTextSize / 4);
    for (uint32_t off = 0; off < kTextSize; off += 4) {
        const uint8_t* p = rom.data() + kTextRomOffset + off;
        const uint32_t word = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
        const uint32_t vram = 0x04000000 + kTextImem + off;
        rabbitizer::InstructionRsp instr{word, vram};
        Op op;
        op.id = instr.getUniqueId();
        op.rs = static_cast<uint8_t>(instr.GetO32_rs());
        op.rt = static_cast<uint8_t>(instr.GetO32_rt());
        op.rd = static_cast<uint8_t>(instr.GetO32_rd());
        op.sa = instr.Get_sa();
        op.imm = instr.Get_immediate();
        op.is_branch = instr.isBranch() || op.id == InstrId::UniqueId::rsp_j || op.id == InstrId::UniqueId::rsp_jal;
        if (op.is_branch) {
            op.target = static_cast<uint16_t>(instr.getBranchVramGeneric() & 0x1FFF);
        }
        op.vd = static_cast<uint8_t>(instr.GetRsp_vd());
        op.vs = static_cast<uint8_t>(instr.GetRsp_vs());
        op.vt = static_cast<uint8_t>(instr.GetRsp_vt());
        op.de = static_cast<uint8_t>(instr.GetRsp_de() & 7);
        op.e = rsp_element(instr);
        g_ops.push_back(op);
    }
    g_loaded = true;
    return true;
}

bool halberd::rsp_audio_loaded() {
    return g_loaded;
}

RspExitReason halberd::rsp_audio_run(uint8_t* rdram, uint32_t ucode_addr) {
    (void)ucode_addr;
    Machine m;
    m.r[1] = 0xFC0;  // the OSTask in DMEM, as RSPRecomp's output starts
    uint32_t pc = kTextImem;
    // A runaway microcode is a bug; stop it rather than hang the audio thread.
    for (uint64_t budget = 50'000'000; budget != 0; budget--) {
        const Op* op = fetch(pc);
        if (op == nullptr) {
            fprintf(stderr, "[halberd] RSP: pc 0x%04X is outside the audio microcode\n", pc);
            return RspExitReason::ImemOverrun;
        }
        if (!is_control(op->id)) {
            const Step s = execute(m, rdram, *op, pc);
            if (s == Step::Broke) return RspExitReason::Broke;
            if (s == Step::Error) return RspExitReason::Unsupported;
            pc += 4;
            continue;
        }
        // Control transfer: decide (with the registers as they are before
        // the delay slot), run the delay slot, then go.
        const uint32_t* r = m.r;
        bool taken = true;
        uint32_t target = op->target;
        switch (op->id) {
            case InstrId::UniqueId::rsp_j:
            case InstrId::UniqueId::rsp_b:
                break;
            case InstrId::UniqueId::rsp_jal:
            case InstrId::UniqueId::rsp_bal:  // bgezal $zero
                m.r[31] = pc + 8;
                break;
            case InstrId::UniqueId::rsp_jr:
                target = (r[op->rs] | 0x1000) & 0x1FFF;
                break;
            case InstrId::UniqueId::rsp_jalr:
                target = (r[op->rs] | 0x1000) & 0x1FFF;
                if (op->rd != 0) m.r[op->rd] = pc + 8;
                break;
            case InstrId::UniqueId::rsp_beqz:  // beq rs, $zero
            case InstrId::UniqueId::rsp_beq: taken = r[op->rs] == r[op->rt]; break;
            case InstrId::UniqueId::rsp_bnez:  // bne rs, $zero
            case InstrId::UniqueId::rsp_bne: taken = r[op->rs] != r[op->rt]; break;
            case InstrId::UniqueId::rsp_bgez: taken = static_cast<int32_t>(r[op->rs]) >= 0; break;
            case InstrId::UniqueId::rsp_bgtz: taken = static_cast<int32_t>(r[op->rs]) > 0; break;
            case InstrId::UniqueId::rsp_blez: taken = static_cast<int32_t>(r[op->rs]) <= 0; break;
            case InstrId::UniqueId::rsp_bltz: taken = static_cast<int32_t>(r[op->rs]) < 0; break;
            default: break;
        }
        const Op* slot = fetch(pc + 4);
        if (slot != nullptr) {
            if (is_control(slot->id)) {
                fprintf(stderr, "[halberd] RSP: branch in a delay slot at 0x%04X\n", pc + 4);
                return RspExitReason::Unsupported;
            }
            const Step s = execute(m, rdram, *slot, pc + 4);
            if (s == Step::Broke) return RspExitReason::Broke;
            if (s == Step::Error) return RspExitReason::Unsupported;
        }
        pc = taken ? target : pc + 8;
    }
    fprintf(stderr, "[halberd] RSP: the audio microcode did not finish\n");
    return RspExitReason::Unsupported;
}
