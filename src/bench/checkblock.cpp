// Copyright (c) 2016-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bench/bench.h>
#include <bench/data/block413567.raw.h>
#include <consensus/validation.h>
#include <kernel/chainparams.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <random.h>
#include <script/script.h>
#include <serialize.h>
#include <streams.h>
#include <util/check.h>
#include <validation.h>

#include <memory>
#include <span>
#include <vector>

// These are the two major time-sinks which happen after we have fully received
// a block off the wire, but before we can relay the block on to peers using
// compact block relay.

static void DeserializeBlockTest(benchmark::Bench& bench)
{
    const auto block_data{benchmark::data::block413567};
    bench.unit("block").run([&] {
        CBlock block;
        SpanReader{block_data} >> TX_WITH_WITNESS(block);
        assert(block.vtx.size() == 1557);
    });
}

// block413567 predates segwit, so also measure a block whose transactions all have witnesses: 2 inputs spending
// P2WPKH outputs (a 72-byte signature and a 33-byte public key each) and 2 P2WPKH outputs.
static void DeserializeSegwitBlockTest(benchmark::Bench& bench)
{
    constexpr size_t NUM_TXS{3000};
    FastRandomContext rng{/*fDeterministic=*/true};
    CBlock block;
    for (size_t i{0}; i < NUM_TXS; ++i) {
        CMutableTransaction mtx;
        mtx.version = 2;
        for (int j{0}; j < 2; ++j) {
            CTxIn& in{mtx.vin.emplace_back(COutPoint{Txid::FromUint256(rng.rand256()), rng.rand32()})};
            in.scriptWitness = CScriptWitness{{rng.randbytes(72), rng.randbytes(33)}};
            mtx.vout.emplace_back(rng.randrange(MAX_MONEY), CScript{} << OP_0 << rng.randbytes(20));
        }
        block.vtx.push_back(MakeTransactionRef(std::move(mtx)));
    }
    DataStream ser;
    ser << TX_WITH_WITNESS(block);

    bench.unit("block").run([&] {
        CBlock deserialized;
        SpanReader{ser} >> TX_WITH_WITNESS(deserialized);
        assert(deserialized.vtx.size() == NUM_TXS);
    });
}

static void CheckBlockTest(benchmark::Bench& bench)
{
    const auto& chain_params{CChainParams::Main()};
    const auto block_data{benchmark::data::block413567};

    CBlock block;
    bench.unit("block")
        .setup([&] {
            block = CBlock{};
            SpanReader{block_data} >> TX_WITH_WITNESS(block);
            assert(block.vtx.size() == 1557);
        })
        .run([&] {
            BlockValidationState validationState;
            const bool checked{CheckBlock(block, validationState, chain_params->GetConsensus())};
            assert(checked);
        });
}

BENCHMARK(DeserializeBlockTest);
BENCHMARK(DeserializeSegwitBlockTest);
BENCHMARK(CheckBlockTest);
