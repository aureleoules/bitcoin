// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <primitives/transaction.h>

#include <consensus/amount.h>
#include <crypto/hex_base.h>
#include <hash.h>
#include <primitives/transaction_identifier.h>
#include <script/script.h>
#include <serialize.h>
#include <tinyformat.h>

#include <algorithm>
#include <cassert>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

std::string COutPoint::ToString() const
{
    return strprintf("COutPoint(%s, %u)", hash.ToString().substr(0,10), n);
}

CTxIn::CTxIn(COutPoint prevoutIn, CScript scriptSigIn, uint32_t nSequenceIn, CScriptWitness scriptWitnessIn)
    : prevout{std::move(prevoutIn)},
      scriptSig{std::move(scriptSigIn)},
      nSequence{nSequenceIn},
      scriptWitness{std::move(scriptWitnessIn)}
{
}

CTxIn::CTxIn(Txid hashPrevTx, uint32_t nOut, CScript scriptSigIn, uint32_t nSequenceIn, CScriptWitness scriptWitnessIn)
    : CTxIn{COutPoint{hashPrevTx, nOut}, std::move(scriptSigIn), nSequenceIn, std::move(scriptWitnessIn)}
{
}

std::string CTxIn::ToString() const
{
    std::string str;
    str += "CTxIn(";
    str += prevout.ToString();
    if (prevout.IsNull())
        str += strprintf(", coinbase %s", HexStr(scriptSig));
    else
        str += strprintf(", scriptSig=%s", HexStr(scriptSig).substr(0, 24));
    if (nSequence != SEQUENCE_FINAL)
        str += strprintf(", nSequence=%u", nSequence);
    str += ')';
    return str;
}

CTxOut::CTxOut(const CAmount& nValueIn, CScript scriptPubKeyIn)
{
    nValue = nValueIn;
    scriptPubKey = scriptPubKeyIn;
}

std::string CTxOut::ToString() const
{
    return strprintf("CTxOut(nValue=%d.%08d, scriptPubKey=%s)", nValue / COIN, nValue % COIN, HexStr(scriptPubKey).substr(0, 30));
}

CMutableTransaction::CMutableTransaction() : version{CTransaction::CURRENT_VERSION}, nLockTime{0} {}
CMutableTransaction::CMutableTransaction(const CTransaction& tx) : vin(tx.vin), vout(tx.vout), version{tx.version}, nLockTime{tx.nLockTime} {}

Txid CMutableTransaction::GetHash() const
{
    return Txid::FromUint256((HashWriter{} << TX_NO_WITNESS(*this)).GetHash());
}

bool CTransaction::ComputeHasWitness() const
{
    return std::any_of(vin.begin(), vin.end(), [](const auto& input) {
        return !input.scriptWitness.empty();
    });
}

Txid CTransaction::ComputeHash() const
{
    return Txid::FromUint256((HashWriter{} << TX_NO_WITNESS(*this)).GetHash());
}

Wtxid CTransaction::ComputeWitnessHash() const
{
    if (!HasWitness()) {
        return Wtxid::FromUint256(hash.ToUint256());
    }

    return Wtxid::FromUint256((HashWriter{} << TX_WITH_WITNESS(*this)).GetHash());
}

CTransaction::CTransaction(std::vector<CTxIn> inputs, std::vector<CTxOut> outputs, uint32_t version, uint32_t locktime)
    : vin(std::move(inputs)),
      vout(std::move(outputs)),
      version{version},
      nLockTime{locktime},
      m_has_witness{ComputeHasWitness()},
      hash{ComputeHash()},
      m_witness_hash{ComputeWitnessHash()}
{
}

CTransaction::CTransaction(DeserializedTx&& deserialized)
    : vin(std::move(deserialized.tx.vin)),
      vout(std::move(deserialized.tx.vout)),
      version{deserialized.tx.version},
      nLockTime{deserialized.tx.nLockTime},
      m_has_witness{ComputeHasWitness()},
      hash{deserialized.hashes ? deserialized.hashes->txid : ComputeHash()},
      m_witness_hash{deserialized.hashes ? deserialized.hashes->wtxid : ComputeWitnessHash()}
{
}

TxHashes ComputeTxHashesFromSerialized(std::span<const std::byte> raw, std::optional<size_t> witness_offset)
{
    if (!witness_offset) {
        // The basic format is what the txid commits to, and without witnesses the wtxid is the txid.
        const uint256 hash{Hash(raw)};
        return {Txid::FromUint256(hash), Wtxid::FromUint256(hash)};
    }
    // The extended format is what the wtxid commits to. The txid commits to the same bytes without the 0x00 dummy
    // and flag byte after the 4-byte version, and without the witness stacks between the outputs and nLockTime.
    constexpr size_t VERSION_SIZE{4}, DUMMY_AND_FLAG_SIZE{2}, LOCKTIME_SIZE{4};
    constexpr size_t INPUTS_OFFSET{VERSION_SIZE + DUMMY_AND_FLAG_SIZE};
    assert(*witness_offset >= INPUTS_OFFSET && *witness_offset + LOCKTIME_SIZE <= raw.size());
    HashWriter txid_hasher;
    txid_hasher.write(raw.first(VERSION_SIZE));
    txid_hasher.write(raw.subspan(INPUTS_OFFSET, *witness_offset - INPUTS_OFFSET));
    txid_hasher.write(raw.last(LOCKTIME_SIZE));
    return {Txid::FromUint256(txid_hasher.GetHash()), Wtxid::FromUint256(Hash(raw))};
}

CTransaction::CTransaction(const CMutableTransaction& tx)
    : CTransaction{tx.vin, tx.vout, tx.version, tx.nLockTime}
{
}

CTransaction::CTransaction(CMutableTransaction&& tx)
    : CTransaction{std::move(tx.vin), std::move(tx.vout), tx.version, tx.nLockTime}
{
}

CAmount CTransaction::GetValueOut() const
{
    CAmount nValueOut = 0;
    for (const auto& tx_out : vout) {
        if (!MoneyRange(tx_out.nValue) || !MoneyRange(nValueOut + tx_out.nValue))
            throw std::runtime_error(std::string(__func__) + ": value out of range");
        nValueOut += tx_out.nValue;
    }
    assert(MoneyRange(nValueOut));
    return nValueOut;
}

unsigned int CTransaction::ComputeTotalSize() const
{
    return ::GetSerializeSize(TX_WITH_WITNESS(*this));
}

std::string CTransaction::ToString() const
{
    std::string str;
    str += strprintf("CTransaction(hash=%s, ver=%u, vin.size=%u, vout.size=%u, nLockTime=%u)\n",
        GetHash().ToString().substr(0,10),
        version,
        vin.size(),
        vout.size(),
        nLockTime);
    for (const auto& tx_in : vin)
        str += "    " + tx_in.ToString() + "\n";
    for (const auto& tx_in : vin)
        str += "    " + tx_in.scriptWitness.ToString() + "\n";
    for (const auto& tx_out : vout)
        str += "    " + tx_out.ToString() + "\n";
    return str;
}
