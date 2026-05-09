// ECE/CS 5544 Final Project (copied from 2 starter) unifiedpass.cpp

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <string>
#include <vector>
#include <llvm/ADT/BitVector.h>
#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/CFG.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instruction.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/PassManager.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/PassPlugin.h>
#include <llvm/Support/raw_ostream.h>

using namespace llvm;

namespace {


    struct CallGraphAnalysisPass : PassInfoMixin<CallGraphAnalysisPass> {

        void recurse_one(Function* F, DenseMap<const Function*, std::vector<Function*>>& hash_table) {
            if (F->isDeclaration()) return;
            for (BasicBlock& BB : *F) {
                for (Instruction& I : BB) {
                    auto* CB = dyn_cast<CallBase>(&I);
                    if (!CB) continue;
                    if (Function* Callee = CB->getCalledFunction()) {
                        if (std::find(hash_table[F].begin(), hash_table[F].end(), Callee) != hash_table[F].end()) {
                            errs() << "Recursion detected, chain broken!\n";
                        }
                        errs() << F->getName() << " calls " << Callee->getName() << "\n";
                        hash_table[F].push_back(Callee);
                        recurse_one(Callee, hash_table);
                    } else {
                        errs() << F->getName() << " has indirect call\n";
                    }
                }
            }
        }

        PreservedAnalyses run(Module& M, ModuleAnalysisManager&) {
            Function* Main = M.getFunction("main");
            DenseMap<const Function*, std::vector<Function*>> call_graph_ht;
            errs() << "Printing the call graph:\n";
            recurse_one(Main, call_graph_ht);
            for (auto& [Key, Val] : call_graph_ht) {
                errs() << "[" << Key->getName() << "] -> ";
                for (size_t i = 0; i < Val.size(); ++i)
                    errs() << "[" << Val[i]->getName() << "], ";
                errs() << "\n";
            }
            return PreservedAnalyses::all();
        }
    };


    // -------------------- Constant Propagation 3-point (starter) --------------------

    struct ConstantPropPass : PassInfoMixin<ConstantPropPass> {
        enum class Kind { Top, Const, Bottom };  // Top=unknown, Bottom=NAC

        struct LVal {
            Kind kind = Kind::Top;
            int64_t c = 0;
            static LVal top() { return { Kind::Top, 0 }; }
            static LVal constant(int64_t v) { return { Kind::Const, v }; }
            static LVal bottom() { return { Kind::Bottom, 0 }; }
            bool operator==(const LVal& o) const { return kind == o.kind && c == o.c; }
            bool operator!=(const LVal& o) const { return !(*this == o); }
        };

        using CPState = DenseMap<const Value*, LVal>;
        struct BlockState {
            CPState in;
            CPState out;
        };

        // Enumerated MEET operator encapsulated below
        static LVal meetVal(LVal a, LVal b) {
            if (a.kind == Kind::Top) return b;
            if (b.kind == Kind::Top) return a;
            if (a.kind == Kind::Bottom || b.kind == Kind::Bottom) return LVal::bottom();
            return (a.c == b.c) ? a : LVal::bottom();
        }

        // Confirms if the value is CONST or UNDEF
        static LVal evalValue(const Value* V, const CPState& st) {
            if (const auto* CI = dyn_cast<ConstantInt>(V)) return LVal::constant(CI->getSExtValue());
            auto it = st.find(V);
            if (it == st.end()) return LVal::top();
            return it->second;
        }
        // Definitions of variables by binary operators with both constant operands are detected
        static LVal evalBinary(const BinaryOperator& BO, const CPState& st) {
            LVal l = evalValue(BO.getOperand(0), st);
            LVal r = evalValue(BO.getOperand(1), st);
            if (l.kind == Kind::Bottom || r.kind == Kind::Bottom) return LVal::bottom();
            else if (l.kind != Kind::Const || r.kind != Kind::Const) return LVal::top();

            if (BO.getOpcode() == Instruction::Add) return LVal::constant(l.c + r.c);
            else if (BO.getOpcode() == Instruction::Sub) return LVal::constant(l.c - r.c);
            else if (BO.getOpcode() == Instruction::Mul) return LVal::constant(l.c * r.c);
            else if (BO.getOpcode() == Instruction::UDiv) return LVal::constant(l.c / r.c);
            else if (BO.getOpcode() == Instruction::SDiv) return LVal::constant(l.c / r.c);
            else return LVal::bottom();
        }

        static LVal evalICMP(const ICmpInst& II, const CPState& st) {
            LVal l = evalValue(II.getOperand(0), st);
            LVal r = evalValue(II.getOperand(1), st);
            if (l.kind == Kind::Bottom || r.kind == Kind::Bottom) return LVal::bottom();
            else if (l.kind != Kind::Const || r.kind != Kind::Const) return LVal::top();
            else return LVal::constant((int)(l.c == r.c));
        }

        static LVal evalPhi(const PHINode& Phi, const DenseMap<const BasicBlock*, BlockState>& states) {
            Value* val1 = Phi.getIncomingValue(0);
            Value* val2 = Phi.getIncomingValue(1);
            BlockState st = states.lookup(Phi.getParent());
            LVal a = evalValue(val1, st.in);
            LVal b = evalValue(val2, st.in);
            return meetVal(a, b);
        }

        static CPState transferBlock(BasicBlock& BB, const CPState& in,
            const DenseMap<const BasicBlock*, BlockState>& states) {
            CPState out = in;
            for (Instruction& I : BB) {
                if (I.getType()->isVoidTy()) continue;

                if (auto* P = dyn_cast<PHINode>(&I)) {
                    out[&I] = evalPhi(*P, states);
                }
                else if (auto* BO = dyn_cast<BinaryOperator>(&I)) {
                    out[&I] = evalBinary(*BO, out);
                }
                else {
                    if (auto* icmp = llvm::dyn_cast<llvm::ICmpInst>(&I)) {
                        out[&I] = evalICMP(*icmp, out);
                    }
                    else if (auto* store = dyn_cast<llvm::StoreInst>(&I)) {
                        out[&I] = evalValue(store->getValueOperand(), out);
                    }
                    else out[&I] = LVal::top();
                }
            }
            return out;
        }

        static bool sameState(const CPState& a, const CPState& b, const std::vector<const Value*>& domain) {
            for (const Value* V : domain) {
                LVal av = a.lookup(V);
                LVal bv = b.lookup(V);
                if (av != bv) return false;
            }
            return true;
        }

        static void printState(raw_ostream& OS, StringRef label, const CPState& st,
            const std::vector<const Value*>& domain, bool showTop = false) {
            OS << "  " << label << ": { ";
            bool first = true;
            for (const Value* V : domain) {
                LVal v = st.lookup(V);
                if (!showTop && v.kind == Kind::Top) continue;
                if (!first) OS << "; ";
                first = false;
                V->printAsOperand(OS, false);
                if (v.kind == Kind::Const) OS << " = " << v.c;
                else if (v.kind == Kind::Bottom) OS << " = NAC";
                else OS << " = TOP";
            }
            OS << " }\n";
        }

        PreservedAnalyses run(Function& F, FunctionAnalysisManager&) {
            outs() << "=== ";
            F.printAsOperand(outs(), false);
            outs() << " ===\n";

            // Domain creation
            std::vector<const Value*> domain;
            for (auto& BB : F) {
                for (auto& I : BB) {
                    if (!I.getType()->isVoidTy()) domain.push_back(&I);
                }
            }

            // Direction of analysis - Forward
            std::vector<BasicBlock*> order;
            order.push_back(&F.getEntryBlock());
            for (size_t i = 0; i < order.size(); ++i) {
                for (BasicBlock* succ : successors(order[i])) {
                    if (std::find(order.begin(), order.end(), succ) == order.end()) order.push_back(succ);
                }
            }

            // Initialize all blocks' INs and OUTs for domain as UNDEF or T
            DenseMap<const BasicBlock*, BlockState> st;
            for (BasicBlock* BB : order) {
                BlockState bs;
                for (const Value* V : domain) {
                    bs.in[V] = LVal::top();
                    bs.out[V] = LVal::top();
                }
                st[BB] = std::move(bs);
            }

            bool changed = true;
            while (changed) {
                changed = false;
                for (BasicBlock* BB : order) {
                    CPState newIn;
                    for (const Value* V : domain) newIn[V] = LVal::top();

                    bool hasPred = false;
                    for (BasicBlock* pred : predecessors(BB)) {
                        hasPred = true;
                        for (const Value* V : domain) newIn[V] = meetVal(newIn.lookup(V), st[pred].out.lookup(V));
                    }
                    if (!hasPred) {
                        for (const Value* V : domain) newIn[V] = LVal::top();
                    }

                    st[BB].in = newIn;
                    CPState newOut = transferBlock(*BB, newIn, st);
                    if (!sameState(st[BB].out, newOut, domain)) {
                        st[BB].out = std::move(newOut);
                        changed = true;
                    }
                }
            }

            for (BasicBlock* BB : order) {
                outs() << "BB: ";
                BB->printAsOperand(outs(), false);
                outs() << "\n";
                printState(outs(), "IN", st[BB].in, domain);
                printState(outs(), "OUT", st[BB].out, domain);
            }

            // Substitute known constants into IR
            unsigned numReplaced = 0;
            std::vector<std::pair<Value*, Constant*>> replacements;
            for (BasicBlock* BB : order) {
                for (auto& I : *BB) {
                    if (I.getType()->isVoidTy() || !I.getType()->isIntegerTy()) continue;
                    LVal v = st[BB].out.lookup(&I);
                    if (v.kind != Kind::Const) continue;
                    replacements.push_back({&I, ConstantInt::getSigned(I.getType(), v.c)});
                }
            }
            for (auto& [V, C] : replacements) {
                if (!V->use_empty()) { V->replaceAllUsesWith(C); ++numReplaced; }
            }

            // Fold icmps with both operands now constant
            SmallVector<Instruction*, 8> toErase;
            for (auto& BB : F) {
                for (auto& I : BB) {
                    auto* Cmp = dyn_cast<ICmpInst>(&I);
                    if (!Cmp) continue;
                    auto* L = dyn_cast<ConstantInt>(Cmp->getOperand(0));
                    auto* R = dyn_cast<ConstantInt>(Cmp->getOperand(1));
                    if (!L || !R) continue;
                    int64_t lv = L->getSExtValue(), rv = R->getSExtValue();
                    bool result;
                    switch (Cmp->getPredicate()) {
                        case ICmpInst::ICMP_EQ:  result = (lv == rv); break;
                        case ICmpInst::ICMP_NE:  result = (lv != rv); break;
                        case ICmpInst::ICMP_SLT: result = (lv <  rv); break;
                        case ICmpInst::ICMP_SLE: result = (lv <= rv); break;
                        case ICmpInst::ICMP_SGT: result = (lv >  rv); break;
                        case ICmpInst::ICMP_SGE: result = (lv >= rv); break;
                        case ICmpInst::ICMP_ULT: result = ((uint64_t)lv < (uint64_t)rv); break;
                        case ICmpInst::ICMP_ULE: result = ((uint64_t)lv <= (uint64_t)rv); break;
                        case ICmpInst::ICMP_UGT: result = ((uint64_t)lv > (uint64_t)rv); break;
                        case ICmpInst::ICMP_UGE: result = ((uint64_t)lv >= (uint64_t)rv); break;
                        default: continue;
                    }
                    Cmp->replaceAllUsesWith(
                        ConstantInt::get(Type::getInt1Ty(F.getContext()), result ? 1 : 0));
                    toErase.push_back(Cmp);
                }
            }
            for (auto* I : toErase) I->eraseFromParent();

            // Replace conditional branches with constant conditions
            SmallVector<BranchInst*, 8> toFold;
            for (auto& BB : F) {
                auto* BI = dyn_cast<BranchInst>(BB.getTerminator());
                if (!BI || !BI->isConditional()) continue;
                if (isa<ConstantInt>(BI->getCondition())) toFold.push_back(BI);
            }
            for (auto* BI : toFold) {
                auto* Cond    = cast<ConstantInt>(BI->getCondition());
                BasicBlock* takenBB = Cond->isZero() ? BI->getSuccessor(1) : BI->getSuccessor(0);
                BasicBlock* deadBB  = Cond->isZero() ? BI->getSuccessor(0) : BI->getSuccessor(1);
                deadBB->removePredecessor(BI->getParent());
                BranchInst::Create(takenBB, BI->getIterator());
                BI->eraseFromParent();
                ++numReplaced;
            }

            return numReplaced > 0 ? PreservedAnalyses::none() : PreservedAnalyses::all();
        }
    };


    // ================================================================================================================
    // Inter-Procedural Constant Propagation Pass
    // ================================================================================================================
    //
    // Figures out which function parameters and return values are always a known constant
    // across the whole program, then rewrites the IR to substitute those constants in
    // and remove branches that can never be taken.
    //
    //  Phase 1 - Build the call graph
    //    Scan every function and record who calls who. Indirect calls and external
    //    library functions are skipped since we don't have their bodies.
    //
    //  Phase 2 - Find SCCs and sort bottom-up (Tarjan's algorithm)
    //    DFS over the call graph. Detects cycles (recursion) as SCCs.
    //    Output is bottom-up order: leaf functions first, main last.
    //    Recursive SCCs are immediately marked NAC for all params and return values
    //    since we can't determine constants across recursive calls.
    //
    //  Phase 3 - Bottom-up summary computation
    //    Process callees before callers. For each non-recursive function, run
    //    intra-procedural constant prop. When a call instruction is hit, look up
    //    the callee's already-computed summary to get its return value instead of
    //    giving up. Store params and retVal in a FunctionSummary when done.
    //
    //  Phase 4 - Top-down propagation (fixpoint)
    //    Reverse order: callers first. Seed each function's parameters with the
    //    actual argument values the caller passes, then re-run intra-procedural
    //    analysis. After processing a caller, record the argument values it passes
    //    to each callee for the next iteration. Repeat until no summary changes.
    //
    //  Phase 5 - Substitute constants into IR
    //    (a) Replace formal parameters that are always Const(k) with that literal.
    //    (b) Replace call results where the callee always returns Const(k) with that literal.
    //    (c) Evaluate icmps with both operands now constant, replace with true/false,
    //        then fold conditional branches into unconditional jumps to the live successor.
    //        Dead successors are left unreachable for a subsequent DCE pass to clean up.
    // ================================================================================================================

    struct InterProcConstantPropPass : PassInfoMixin<InterProcConstantPropPass> {

        // Each variable gets one of three labels:
        //   Top    = we haven't seen it yet / don't know
        //   Const  = it's always this specific number
        //   Bottom = it takes different values (NAC - not a constant)
        enum class Kind { Top, Const, Bottom };

        struct LVal {
            Kind kind = Kind::Top;
            int64_t c  = 0;

            static LVal top()              { return {Kind::Top,    0}; }
            static LVal constant(int64_t v){ return {Kind::Const,  v}; }
            static LVal bottom()           { return {Kind::Bottom,  0}; }

            bool operator==(const LVal& o) const { return kind == o.kind && c == o.c; }
            bool operator!=(const LVal& o) const { return !(*this == o); }
        };

        // Meet operator: combine two lattice values at a merge point.
        // Top + anything = that thing (Top means "no info yet").
        // Bottom + anything = Bottom (once NAC, always NAC).
        // Const(c) + Const(c) = Const(c), but Const(3) + Const(5) = Bottom.
        static LVal meetVal(LVal a, LVal b) {
            if (a.kind == Kind::Top)    return b;
            if (b.kind == Kind::Top)    return a;
            if (a.kind == Kind::Bottom || b.kind == Kind::Bottom) return LVal::bottom();
            return (a.c == b.c) ? a : LVal::bottom();
        }

        // Stores what we've figured out about a function so far.
        // params[i] is the lattice value for the i-th argument across all call sites.
        // retVal is the lattice value of whatever the function returns.
        struct FunctionSummary {
            std::vector<LVal> params;   
            LVal              retVal  = LVal::top();
            bool              computed = false;
        };

        // CPState: maps LLVM Values to their lattice element inside one function
        using CPState = DenseMap<const Value*, LVal>;

        struct BlockState {
            CPState in;
            CPState out;
        };

        // Helper: look up V's lattice value. If it's a literal constant in the IR,
        // return that directly. Otherwise check our state map.

        static LVal evalValue(const Value* V, const CPState& st) {
            if (const auto* CI = dyn_cast<ConstantInt>(V))
                return LVal::constant(CI->getSExtValue());
            auto it = st.find(V);
            return (it != st.end()) ? it->second : LVal::top();
        }

        static LVal evalBinary(const BinaryOperator& BO, const CPState& st) {
            LVal l = evalValue(BO.getOperand(0), st);
            LVal r = evalValue(BO.getOperand(1), st);
            if (l.kind == Kind::Bottom || r.kind == Kind::Bottom) return LVal::bottom();
            if (l.kind != Kind::Const  || r.kind != Kind::Const)  return LVal::top();
            switch (BO.getOpcode()) {
                case Instruction::Add:  return LVal::constant(l.c + r.c);
                case Instruction::Sub:  return LVal::constant(l.c - r.c);
                case Instruction::Mul:  return LVal::constant(l.c * r.c);
                case Instruction::SDiv:
                case Instruction::UDiv:
                    if (r.c == 0) return LVal::bottom(); // avoid UB
                    return LVal::constant(l.c / r.c);
                default:               return LVal::bottom();
            }
        }

        static LVal evalICMP(const ICmpInst& II, const CPState& st) {
            LVal l = evalValue(II.getOperand(0), st);
            LVal r = evalValue(II.getOperand(1), st);
            if (l.kind == Kind::Bottom || r.kind == Kind::Bottom) return LVal::bottom();
            if (l.kind != Kind::Const  || r.kind != Kind::Const)  return LVal::top();
            // simple equality; a full implementation would handle all predicates
            return LVal::constant(static_cast<int64_t>(l.c == r.c));
        }

        static LVal evalPhi(const PHINode& Phi,
                            const DenseMap<const BasicBlock*, BlockState>& states) {
            LVal result = LVal::top();
            for (unsigned i = 0; i < Phi.getNumIncomingValues(); ++i) {
                const Value*     val   = Phi.getIncomingValue(i);
                const BasicBlock* pred = Phi.getIncomingBlock(i);
                auto it = states.find(pred);
                if (it == states.end()) continue;          // predecessor not yet visited
                LVal incoming = evalValue(val, it->second.out);
                result = meetVal(result, incoming);
            }
            return result;
        }

        // Compute the OUT state for one basic block given its IN state.
        // This is the transfer function - it walks each instruction and updates
        // the lattice values.  For call instructions we look up the callee's
        // summary to get its return value instead of just marking it NAC.
        static CPState transferBlock(
            BasicBlock& BB,
            const CPState& in,
            const DenseMap<const BasicBlock*, BlockState>& states,
            const DenseMap<const Function*, FunctionSummary>& summaries,
            const std::vector<LVal>& ctxParams)
        {
            CPState out = in;

            for (Instruction& I : BB) {
                if (I.getType()->isVoidTy()) continue; // void instructions don't produce a value

                // ---- PHI node ----
                if (auto* P = dyn_cast<PHINode>(&I)) {
                    out[&I] = evalPhi(*P, states);
                    continue;
                }

                // ---- Binary arithmetic ----
                if (auto* BO = dyn_cast<BinaryOperator>(&I)) {
                    out[&I] = evalBinary(*BO, out);
                    continue;
                }

                // ---- Integer comparison ----
                if (auto* CMP = dyn_cast<ICmpInst>(&I)) {
                    out[&I] = evalICMP(*CMP, out);
                    continue;
                }

                // For call instructions, look up what the callee returns.
                // If we don't have a summary yet, or it's an indirect call, be
                // conservative and mark the result NAC.
                if (auto* CB = dyn_cast<CallBase>(&I)) {
                    Function* callee = CB->getCalledFunction();

                    // Can't analyze function pointers or external library functions
                    if (!callee || callee->isDeclaration()) {
                        out[&I] = LVal::bottom();
                        continue;
                    }

                    auto sit = summaries.find(callee);
                    if (sit == summaries.end() || !sit->second.computed) {
                        // No summary yet - callee hasn't been analyzed, assume worst case
                        out[&I] = LVal::bottom();
                        continue;
                    }

                    // Use the callee's precomputed return value from its summary
                    out[&I] = sit->second.retVal;
                    continue;
                }

                //Everything else 
                if (auto* store = dyn_cast<StoreInst>(&I)) {
                    out[&I] = evalValue(store->getValueOperand(), out);
                } else {
                    out[&I] = LVal::top();
                }
            }

            return out;
        }

        static bool sameState(const CPState& a, const CPState& b,
                               const std::vector<const Value*>& domain) {
            for (const Value* V : domain) {
                if (a.lookup(V) != b.lookup(V)) return false;
            }
            return true;
        }

        // Run intra-procedural constant propagation inside function F.
        // ctxParams lets us seed the formal parameters with known values from
        // the caller (top-down phase). If ctxParams is empty we just start
        // everything as TOP (bottom-up phase, no caller info yet).
        // Returns the per-block IN/OUT states and fills in summary.
        static DenseMap<const BasicBlock*, BlockState> runIntraWithSummaries(
            Function& F,
            const DenseMap<const Function*, FunctionSummary>& summaries,
            const std::vector<LVal>& ctxParams,
            FunctionSummary& summaryOut)
        {
            // Domain = everything we're tracking: function args + all non-void instructions
            std::vector<const Value*> domain;
            for (auto& A : F.args())   domain.push_back(&A);
            for (auto& BB : F)
                for (auto& I : BB)
                    if (!I.getType()->isVoidTy()) domain.push_back(&I);

            // Visit blocks in BFS order (entry first, then successors) for a forward pass
            std::vector<BasicBlock*> order;
            order.push_back(&F.getEntryBlock());
            for (size_t i = 0; i < order.size(); ++i)
                for (BasicBlock* succ : successors(order[i]))
                    if (std::find(order.begin(), order.end(), succ) == order.end())
                        order.push_back(succ);

            // Start everything as TOP (unknown) before the first iteration
            DenseMap<const BasicBlock*, BlockState> st;
            for (BasicBlock* BB : order) {
                BlockState bs;
                for (const Value* V : domain) { bs.in[V] = LVal::top(); bs.out[V] = LVal::top(); }
                st[BB] = std::move(bs);
            }

            // If we have caller context (top-down phase), seed the parameters with
            // the known argument values. Otherwise leave them as TOP.
            {
                CPState& entryIn = st[&F.getEntryBlock()].in;
                unsigned i = 0;
                for (auto& A : F.args()) {
                    if (i < ctxParams.size())
                        entryIn[&A] = ctxParams[i];
                    else
                        entryIn[&A] = LVal::top();
                    ++i;
                }
            }

            // Standard dataflow fixed-point loop: keep iterating until nothing changes
            bool changed = true;
            while (changed) {
                changed = false;
                for (BasicBlock* BB : order) {
                    // IN = meet of all predecessor OUT states
                    CPState newIn;
                    for (const Value* V : domain) newIn[V] = LVal::top();

                    bool hasPred = false;
                    for (BasicBlock* pred : predecessors(BB)) {
                        hasPred = true;
                        for (const Value* V : domain)
                            newIn[V] = meetVal(newIn.lookup(V), st[pred].out.lookup(V));
                    }

                    // For the entry block, keep the seeded parameter values instead
                    // of overwriting them with TOP from the meet above
                    if (BB == &F.getEntryBlock()) {
                        for (auto& A : F.args())
                            newIn[&A] = st[BB].in.lookup(&A);
                    } else if (!hasPred) {
                        for (const Value* V : domain) newIn[V] = LVal::top();
                    }

                    st[BB].in = newIn;

                    CPState newOut = transferBlock(*BB, newIn, st, summaries, ctxParams);
                    if (!sameState(st[BB].out, newOut, domain)) {
                        st[BB].out = std::move(newOut);
                        changed    = true;
                    }
                }
            }

            // Build the summary from the converged state.
            // The return value is the meet of all return instructions in the function.
            LVal retLattice = LVal::top();
            for (BasicBlock* BB : order) {
                auto* RI = dyn_cast<ReturnInst>(BB->getTerminator());
                if (!RI) continue;
                Value* rv = RI->getReturnValue();
                if (!rv) continue;
                LVal v = evalValue(rv, st[BB].out);
                retLattice = meetVal(retLattice, v);
            }
            summaryOut.retVal   = retLattice;
            summaryOut.computed = true;

            // Record what values each parameter had at the entry (from context or TOP)
            unsigned numFormals = F.arg_size();
            summaryOut.params.resize(numFormals, LVal::top());
            {
                unsigned i = 0;
                for (auto& A : F.args()) {
                    LVal seen = st[&F.getEntryBlock()].in.lookup(&A);
                    summaryOut.params[i] = meetVal(summaryOut.params[i], seen);
                    ++i;
                }
            }

            return st;
        }

        // Build two maps: callers[F] = who calls F, callees[F] = who F calls.
        // We only track direct calls to functions defined in this module.
        static void buildCallGraph(
            Module& M,
            DenseMap<const Function*, std::vector<Function*>>& callers,
            DenseMap<const Function*, std::vector<Function*>>& callees)
        {
            for (auto& F : M) {
                if (F.isDeclaration()) continue;
                for (auto& BB : F) {
                    for (auto& I : BB) {
                        auto* CB = dyn_cast<CallBase>(&I);
                        if (!CB) continue;
                        Function* callee = CB->getCalledFunction();
                        if (!callee || callee->isDeclaration()) continue;
                        // Don't add duplicate edges if the same callee appears multiple times
                        auto& cv = callees[&F];
                        if (std::find(cv.begin(), cv.end(), callee) == cv.end())
                            cv.push_back(callee);
                        auto& crv = callers[callee];
                        if (std::find(crv.begin(), crv.end(), &F) == crv.end())
                            crv.push_back(&F);
                    }
                }
            }
        }

        // True if F calls itself directly
        static bool hasSelfLoop(Function* F,
            const DenseMap<const Function*, std::vector<Function*>>& callees)
        {
            auto it = callees.find(F);
            if (it == callees.end()) return false;
            return std::find(it->second.begin(), it->second.end(), F) != it->second.end();
        }

        // Tarjan's SCC algorithm on the call graph.
        // Returns SCCs in bottom-up order (leaf SCCs first, callers last).
        // Each inner vector is one SCC. Size > 1 or a self-loop means recursion.
        //
        // State is kept in a small helper struct so we can use plain recursion
        // instead of a std::function lambda.
        struct TarjanDFS {
            const DenseMap<const Function*, std::vector<Function*>>& callees;
            std::vector<std::vector<Function*>>& result;
            DenseMap<const Function*, bool> visited;
            DenseMap<const Function*, int>  disc;
            DenseMap<const Function*, int>  low;
            DenseMap<const Function*, bool> onStack;
            std::vector<Function*>          stk;
            int timer = 0;

            TarjanDFS(const DenseMap<const Function*, std::vector<Function*>>& c,
                      std::vector<std::vector<Function*>>& r)
                : callees(c), result(r) {}

            void visit(Function* F) {
                visited[F] = true;
                disc[F] = low[F] = timer++;
                stk.push_back(F);
                onStack[F] = true;

                auto it = callees.find(F);
                if (it != callees.end()) {
                    for (Function* callee : it->second) {
                        if (!visited[callee]) {
                            visit(callee);
                            low[F] = std::min(low[F], low[callee]);
                        } else if (onStack[callee]) {
                            low[F] = std::min(low[F], disc[callee]);
                        }
                    }
                }

                // F is the root of its SCC when low-link equals discovery time
                if (low[F] == disc[F]) {
                    std::vector<Function*> scc;
                    Function* w;
                    do {
                        w = stk.back(); stk.pop_back();
                        onStack[w] = false;
                        scc.push_back(w);
                    } while (w != F);
                    result.push_back(std::move(scc));
                }
            }
        };

        static std::vector<std::vector<Function*>> computeSCCs(
            Module& M,
            const DenseMap<const Function*, std::vector<Function*>>& callees)
        {
            std::vector<std::vector<Function*>> result;
            TarjanDFS dfs{callees, result};

            if (Function* Main = M.getFunction("main"))
                if (!Main->isDeclaration()) dfs.visit(Main);
            for (auto& F : M)
                if (!F.isDeclaration() && !dfs.visited[&F])
                    dfs.visit(&F);

            return result;
        }

        // Print a function's summary 
        static void printSummary(raw_ostream& OS, const Function& F,
                                  const FunctionSummary& S) {
            OS << "  @" << F.getName() << ":\n";
            unsigned i = 0;
            for (const auto& A : F.args()) {
                OS << "    arg %" << A.getName() << " = ";
                if (S.params[i].kind == Kind::Const)
                    OS << S.params[i].c << "  (always this constant)\n";
                else if (S.params[i].kind == Kind::Bottom)
                    OS << "varies  (not a constant)\n";
                else
                    OS << "unknown  (no callers seen yet)\n";
                ++i;
            }
            OS << "    returns = ";
            if (S.retVal.kind == Kind::Const)
                OS << S.retVal.c << "  (always this constant)\n";
            else if (S.retVal.kind == Kind::Bottom)
                OS << "varies  (not a constant)\n";
            else
                OS << "unknown\n";
        }

        static void printCPState(raw_ostream& OS, StringRef lbl,
                                  const CPState& cps,
                                  const std::vector<const Value*>& domain) {
            OS << "    " << lbl << ": { ";
            bool first = true;
            for (const Value* V : domain) {
                LVal v = cps.lookup(V);
                if (v.kind == Kind::Top) continue;
                if (!first) OS << "; ";
                first = false;
                V->printAsOperand(OS, false);
                if (v.kind == Kind::Const)  OS << " = " << v.c;
                else                         OS << " = NAC";
            }
            OS << " }\n";
        }

        //  substitute constants, fold call results, eliminate dead branches.
        // Returns total number of values replaced (0 means IR unchanged).
        static unsigned substituteAndFold(
            Module& M,
            DenseMap<const Function*, FunctionSummary>& summaries,
            const DenseMap<const Function*, std::vector<Function*>>& callees,
            const std::vector<std::vector<Function*>>& topDownSCCs)
        {
            unsigned numReplaced = 0;

            // 5a: replace formal parameters that always receive the same constant
            outs() << "--- Substituting Constants into IR ---\n";
            for (auto& scc : topDownSCCs) {
                bool recursive = scc.size() > 1 ||
                    (scc.size() == 1 && hasSelfLoop(scc[0], callees));
                if (recursive) continue;

                Function* F = scc[0];
                if (F->isDeclaration()) continue;

                std::vector<std::pair<Value*, Constant*>> replacements;
                unsigned idx = 0;
                for (auto& A : F->args()) {
                    if (idx < summaries[F].params.size() &&
                        summaries[F].params[idx].kind == Kind::Const &&
                        A.getType()->isIntegerTy()) {
                        replacements.push_back({
                            &A,
                            ConstantInt::getSigned(A.getType(), summaries[F].params[idx].c)
                        });
                    }
                    ++idx;
                }
                for (auto& [V, C] : replacements) {
                    if (!V->use_empty()) {
                        outs() << "  @" << F->getName() << ": ";
                        V->printAsOperand(outs(), false);
                        outs() << "  ->  " << *C << "\n";
                        V->replaceAllUsesWith(C);
                        ++numReplaced;
                    }
                }
            }

            // fold call results when the callee always returns a known constant
            outs() << "--- Folding Constant Call Results ---\n";
            unsigned callResultsFolded = 0;
            for (auto& F : M) {
                if (F.isDeclaration()) continue;
                std::vector<std::pair<Value*, Constant*>> callReplacements;
                for (auto& BB : F) {
                    for (auto& I : BB) {
                        auto* CI = dyn_cast<CallInst>(&I);
                        if (!CI) continue;
                        Function* callee = CI->getCalledFunction();
                        if (!callee || callee->isDeclaration()) continue;
                        if (CI->getType()->isVoidTy() || !CI->getType()->isIntegerTy()) continue;
                        auto it = summaries.find(callee);
                        if (it == summaries.end() || !it->second.computed) continue;
                        if (it->second.retVal.kind != Kind::Const) continue;
                        callReplacements.push_back({
                            CI,
                            ConstantInt::getSigned(CI->getType(), it->second.retVal.c)
                        });
                    }
                }
                for (auto& [V, C] : callReplacements) {
                    if (!V->use_empty()) {
                        outs() << "  @" << F.getName() << ": call result  ->  " << *C << "\n";
                        V->replaceAllUsesWith(C);
                        ++callResultsFolded;
                        ++numReplaced;
                    }
                }
            }
            outs() << "Call results folded: " << callResultsFolded << "\n";

            // 5c: evaluate icmps with constant operands, then fold conditional branches
            outs() << "--- Folding Dead Branches ---\n";
            unsigned branchesFolded = 0;
            for (auto& F : M) {
                if (F.isDeclaration()) continue;

                SmallVector<Instruction*, 8> icmpsToErase;
                for (auto& BB : F) {
                    for (auto& I : BB) {
                        auto* Cmp = dyn_cast<ICmpInst>(&I);
                        if (!Cmp) continue;
                        auto* L = dyn_cast<ConstantInt>(Cmp->getOperand(0));
                        auto* R = dyn_cast<ConstantInt>(Cmp->getOperand(1));
                        if (!L || !R) continue;

                        int64_t lv = L->getSExtValue(), rv = R->getSExtValue();
                        bool result;
                        switch (Cmp->getPredicate()) {
                            case ICmpInst::ICMP_EQ:  result = (lv == rv); break;
                            case ICmpInst::ICMP_NE:  result = (lv != rv); break;
                            case ICmpInst::ICMP_SLT: result = (lv <  rv); break;
                            case ICmpInst::ICMP_SLE: result = (lv <= rv); break;
                            case ICmpInst::ICMP_SGT: result = (lv >  rv); break;
                            case ICmpInst::ICMP_SGE: result = (lv >= rv); break;
                            case ICmpInst::ICMP_ULT: result = ((uint64_t)lv < (uint64_t)rv); break;
                            case ICmpInst::ICMP_ULE: result = ((uint64_t)lv <= (uint64_t)rv); break;
                            case ICmpInst::ICMP_UGT: result = ((uint64_t)lv > (uint64_t)rv); break;
                            case ICmpInst::ICMP_UGE: result = ((uint64_t)lv >= (uint64_t)rv); break;
                            default: continue;
                        }
                        Cmp->replaceAllUsesWith(
                            ConstantInt::get(Type::getInt1Ty(F.getContext()), result ? 1 : 0));
                        icmpsToErase.push_back(Cmp);
                    }
                }
                for (auto* I : icmpsToErase) I->eraseFromParent();

                SmallVector<BranchInst*, 8> toFold;
                for (auto& BB : F) {
                    auto* BI = dyn_cast<BranchInst>(BB.getTerminator());
                    if (!BI || !BI->isConditional()) continue;
                    if (isa<ConstantInt>(BI->getCondition())) toFold.push_back(BI);
                }
                for (auto* BI : toFold) {
                    auto* Cond      = cast<ConstantInt>(BI->getCondition());
                    BasicBlock* takenBB = Cond->isZero() ? BI->getSuccessor(1) : BI->getSuccessor(0);
                    BasicBlock* deadBB  = Cond->isZero() ? BI->getSuccessor(0) : BI->getSuccessor(1);
                    outs() << "  @" << F.getName() << ": folded branch, dead successor ";
                    deadBB->printAsOperand(outs(), false);
                    outs() << "\n";
                    deadBB->removePredecessor(BI->getParent());
                    BranchInst::Create(takenBB, BI->getIterator());
                    BI->eraseFromParent();
                    ++branchesFolded;
                }
            }
            outs() << "Dead branches folded: " << branchesFolded << "\n";
            outs() << "Total substitutions: " << numReplaced << "\n";

            return numReplaced;
        }

        // Entry point - LLVM calls this on the whole module
        PreservedAnalyses run(Module& M, ModuleAnalysisManager&) {
            outs() << "\n";
            outs() << "=======================================================\n";
            outs() << "  Inter-Procedural Constant Propagation \n";
            outs() << "=======================================================\n\n";

            // Phase 1: figure out who calls who
            DenseMap<const Function*, std::vector<Function*>> callers, callees;
            buildCallGraph(M, callers, callees);

            outs() << "--- Call Graph ---\n";
            for (auto& F : M) {
                if (F.isDeclaration()) continue;
                outs() << "  @" << F.getName() << " calls: ";
                auto it = callees.find(&F);
                if (it == callees.end() || it->second.empty()) {
                    outs() << "(none)";
                } else {
                    bool first = true;
                    for (Function* callee : it->second) {
                        if (!first) outs() << ", ";
                        outs() << "@" << callee->getName();
                        first = false;
                    }
                }
                outs() << "\n";
            }
            outs() << "\n";

            // Phase 2: find SCCs using Tarjan's - gives bottom-up order automatically
            auto sccs = computeSCCs(M, callees);

            outs() << "--- Bottom-Up SCC Order ---\n  ";
            for (size_t i = 0; i < sccs.size(); ++i) {
                if (i) outs() << " -> ";
                bool recursive = sccs[i].size() > 1 ||
                    (sccs[i].size() == 1 && hasSelfLoop(sccs[i][0], callees));
                if (!recursive) {
                    outs() << "@" << sccs[i][0]->getName();
                } else {
                    outs() << "[";
                    for (size_t j = 0; j < sccs[i].size(); ++j) {
                        if (j) outs() << ", ";
                        outs() << "@" << sccs[i][j]->getName();
                    }
                    outs() << "]*"; // * = recursive SCC
                }
            }
            outs() << "\n\n";

            // Phase 3: bottom-up summary computation.
            // Recursive SCCs (size > 1 or self-loop) are marked NAC
            // because we can't determine constants across recursive calls.
            DenseMap<const Function*, FunctionSummary> summaries;

            outs() << "--- Bottom-Up Summary Computation ---\n";
            for (auto& scc : sccs) {
                bool recursive = scc.size() > 1 ||
                    (scc.size() == 1 && hasSelfLoop(scc[0], callees));

                if (recursive) {
                    outs() << "  [Recursive SCC - conservatively marking NAC]\n";
                    for (Function* F : scc) {
                        if (F->isDeclaration()) continue;
                        FunctionSummary S;
                        S.params.resize(F->arg_size(), LVal::bottom());
                        S.retVal   = LVal::bottom();
                        S.computed = true;
                        summaries[F] = S;
                        printSummary(outs(), *F, S);
                    }
                } else {
                    Function* F = scc[0];
                    if (F->isDeclaration()) continue;
                    FunctionSummary S;
                    S.params.resize(F->arg_size(), LVal::top());
                    std::vector<LVal> noContext;
                    auto blockStates = runIntraWithSummaries(*F, summaries, noContext, S);
                    summaries[F] = S;
                    printSummary(outs(), *F, S);
                }
            }
            outs() << "\n";

            // Phase 4: top-down propagation - push known argument values into callees.
            // We process callers before callees (reverse of bottom-up SCC order).
            // Recursive SCCs are skipped in the fixpoint - their summaries are already
            // NAC 
            outs() << "--- Top-Down Propagation & Final Block States ---\n";
            std::vector<std::vector<Function*>> topDownSCCs(sccs.rbegin(), sccs.rend());

            DenseMap<const Function*, DenseMap<const BasicBlock*, BlockState>> allBlockStates;

            // Keep repeating until no summary changes. Each iteration, callers are
            // processed first so they can push argument values down to their callees.
            // This always terminates because values only move one way: TOP -> Const -> NAC.
            bool summariesChanged = true;
            while (summariesChanged) {
                summariesChanged = false;

                // Reset call-site context at the start of each iteration
                DenseMap<const Function*, std::vector<LVal>> callSiteContext;
                if (Function* Main = M.getFunction("main"))
                    callSiteContext[Main] = {};

                for (auto& scc : topDownSCCs) {
                    bool recursive = scc.size() > 1 ||
                        (scc.size() == 1 && hasSelfLoop(scc[0], callees));

                    for (Function* F : scc) {
                        if (F->isDeclaration()) continue;

                        std::vector<LVal> ctx;
                        auto ctxIt = callSiteContext.find(F);
                        if (ctxIt != callSiteContext.end()) ctx = ctxIt->second;

                        FunctionSummary oldSummary = summaries[F];
                        FunctionSummary refinedS;
                        refinedS.params.resize(F->arg_size(), LVal::top());
                        auto blockStates = runIntraWithSummaries(*F, summaries, ctx, refinedS);

                        // Don't update summaries for recursive functions - they stay NAC.
                        // For non-recursive functions, check if anything changed.
                        if (!recursive) {
                            if (refinedS.retVal != oldSummary.retVal ||
                                refinedS.params  != oldSummary.params)
                                summariesChanged = true;
                            summaries[F] = refinedS;
                        }
                        allBlockStates[F] = blockStates;

                        // For each call site in this function, record what argument values
                        // are being passed to each callee so we can use them next iteration
                        for (auto& BB : *F) {
                            auto bsIt = blockStates.find(&BB);
                            if (bsIt == blockStates.end()) continue;
                            const CPState& outState = bsIt->second.out;

                            for (auto& I : BB) {
                                auto* CB = dyn_cast<CallBase>(&I);
                                if (!CB) continue;
                                Function* callee = CB->getCalledFunction();
                                if (!callee || callee->isDeclaration()) continue;

                                unsigned numArgs = CB->arg_size();
                                auto& ctxVec = callSiteContext[callee];
                                if (ctxVec.empty()) ctxVec.resize(numArgs, LVal::top());

                                for (unsigned i = 0; i < numArgs && i < ctxVec.size(); ++i) {
                                    LVal actual = evalValue(CB->getArgOperand(i), outState);
                                    ctxVec[i] = meetVal(ctxVec[i], actual);
                                }
                            }
                        }
                    }
                }
            }

            // Print the final converged results for each function
            for (auto& scc : topDownSCCs) {
                for (Function* F : scc) {
                    if (F->isDeclaration()) continue;
                    printSummary(outs(), *F, summaries[F]);
                }
            }

            // Phase 5: substitute constants and fold dead branches
            unsigned numReplaced = substituteAndFold(M, summaries, callees, topDownSCCs);

            outs() << "Run -passes='dce' to remove dead blocks and unused instructions.\n";
            outs() << "=======================================================\n";
            outs() << "  Inter-Procedural Constant Propagation: DONE\n";
            outs() << "=======================================================\n\n";

            return numReplaced > 0 ? PreservedAnalyses::none() : PreservedAnalyses::all();
        }
    };

}  // namespace


// ************************************************************************************************


extern "C" LLVM_ATTRIBUTE_WEAK PassPluginLibraryInfo llvmGetPassPluginInfo() {
    return { LLVM_PLUGIN_API_VERSION, "UnifiedPass", "v0.4-interprocCP", [](PassBuilder& PB) {

              // ---- Function passes ----
              PB.registerPipelineParsingCallback(
                  [](StringRef Name, FunctionPassManager& FPM,
                     ArrayRef<PassBuilder::PipelineElement>) -> bool {
                      if (Name == "constantprop") {
                          FPM.addPass(ConstantPropPass());
                          return true;
                      }
                      return false;
                  });

              // ---- Module passes ----
              PB.registerPipelineParsingCallback(
                  [](StringRef Name, ModulePassManager& MPM,
                     ArrayRef<PassBuilder::PipelineElement>) -> bool {
                      if (Name == "callgraphana") {
                          MPM.addPass(CallGraphAnalysisPass());
                          return true;
                      }
                      if (Name == "interproccp") {
                          // NEW: summary-based inter-procedural constant propagation
                          MPM.addPass(InterProcConstantPropPass());
                          return true;
                      }
                      return false;
                  });
              } };
}
