/** \file     Method3ASAMVP.cpp
    \brief    Metoda 3: zpráva se schová do indexu AMVP kandidáta

*/

#include "Method3ASAMVP.h"
#include "TComPic.h"
#include "TComTrQuant.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

//! \ingroup TLibCommon
//! \{


namespace
{
	// Mapování soøadnice MVD na kódové èíslo pro Exp-Golomb
    // Kladné hodnoty se mapují na lichá èísla, záporné na sudá
    static Int xCodeNumComponent(Int v)
    {
        if (v > 0)
        {
            return 2 * v - 1;
        }
        return -2 * v;
    }

	// Odhad bitù pro Exp-Golomb
    // Vrací poèet bitù, které zabere kódování daného èísla
    static UInt xExpGolombBitsForCodeNum(Int codeNum)
    {
        const Int argument = codeNum + 1;
        if (argument <= 1)
        {
            return 0;
        }
        return static_cast<UInt>(2.0 * std::ceil(std::log2(static_cast<Double>(argument))));
    }

} // namespace


// Konstruktor a destruktor
Method3ASAMVP::Method3ASAMVP()
    : m_payloadOffset(0)
    , m_payloadSizeBytes(0)
    , m_originalPayloadByteCount(0)
    , m_payloadSizeBytesKnown(false)
    , m_gopSize(0)
    , m_framesInGop(0)
    , m_pass2Active(false)
    , m_pass2EmbedActive(false)
    , m_gopPass1Collecting(false)
    , m_partitionLockValid(false)
    , m_interLockValid(false)
    , m_intraLockValid(false)
    , m_alpha(0.2)
    , m_stcHeight(10)
    , m_hasGopSlotsSei(false)
    , m_decoderCollectSlots(false)
    , m_lastEmbeddedPayloadBits(0)
    , m_decoderGopSeiPayloadBits(0)
{
}

Method3ASAMVP::~Method3ASAMVP()
{
}

Int Method3ASAMVP::getMethodId() const
{
    return DATA_HIDING_METHOD_3A_SAMVP;
}

// True, protože metoda 3A potøebuje dva prùchody pro celý GOP
Bool Method3ASAMVP::requiresGopTwoPass() const
{
    return true;
}

// True, protože metoda 3A potøebuje odložit zápis snímku, dokud se neprovede druhý prùchod
Bool Method3ASAMVP::shouldDeferAccessUnitWrite() const
{
    return m_gopPass1Collecting && !m_pass2EmbedActive;
}

// True, pokud je aktivní druhý prùchod a je platný lock dìlení blokù
Bool Method3ASAMVP::isPass2PartitionLocked() const
{
    return m_pass2EmbedActive && m_partitionLockValid;
}

// True, pokud je aktivní druhý prùchod a je platná lock inter predikce
Bool Method3ASAMVP::isPass2EmbeddingActive() const
{
    return m_pass2Active && m_pass2EmbedActive;
}

// True, pokud je aktivní druhý prùchod
Bool Method3ASAMVP::isPass2Active() const
{
    return m_pass2Active;
}

// Odhad bitù pro pohybový rozdíl (MVD) 
UInt Method3ASAMVP::xBitsOfMvd(const TComMv& mvd) const
{
    const UInt bitsDx = xExpGolombBitsForCodeNum(xCodeNumComponent(mvd.getHor()));
    const UInt bitsDy = xExpGolombBitsForCodeNum(xCodeNumComponent(mvd.getVer()));
    // +2 jsou bity znaménka rozdílu
    return bitsDx + bitsDy + 2;
}

// Cena prohození indexu je rozdíl bitù obou pohybových rozdílù
// STC se snaží minimalizovat celkovou cenu, proto se vybere index s menší cenou
Double Method3ASAMVP::xComputeRho(const TComMv& mv0, const TComMv& mv1, const TComMv& mvFinal) const
{
    const TComMv mvd0 = mvFinal - mv0;
    const TComMv mvd1 = mvFinal - mv1;

	// Rozdíl v poètu bitù pro Exp-Golomb kódování pohybového rozdílu
    const Double r0 = static_cast<Double>(xBitsOfMvd(mvd0)) + 1.0;
    const Double r1 = static_cast<Double>(xBitsOfMvd(mvd1)) + 1.0;
    const Double diff = r0 - r1;
    return (diff >= 0.0) ? diff : -diff;
}

// Vypoèítá globální klíè pro PU, který je unikátní pro každý blok v rámci snímku a GOP
// Adresa bloku 
uint64_t Method3ASAMVP::xGlobalPuKey(const TComDataCU* cu, UInt absPartIdx) const
{
    const uint64_t localKey =
        static_cast<uint64_t>(cu->getCtuRsAddr()) * static_cast<uint64_t>(cu->getPic()->getNumPartitionsInCtu())
        + static_cast<uint64_t>(cu->getZorderIdxInCtu())
        + static_cast<uint64_t>(absPartIdx);

    const uint32_t pocKey = static_cast<uint32_t>(cu->getPic()->getPOC());
    return (static_cast<uint64_t>(pocKey) << 32) | localKey;
}

// Adresa slotu je kombinace adresy bloku a seznamu referenèních snímkù (L0 nebo L1)
uint64_t Method3ASAMVP::xGlobalSlotKey(const TComDataCU* cu, UInt absPartIdx, RefPicList refList) const
{
    return xGlobalPuKey(cu, absPartIdx) * 2ull + static_cast<uint64_t>(refList);
}

// Nejvìtší délka zprávy, kterou lze vložit do STC pro daný poèet slotù a výšku STC
std::size_t Method3ASAMVP::xMaxStcPayloadForCover(std::size_t coverN, uint32_t height)
{
    if (coverN == 0 || height == 0)
    {
        return 0;
    }
    return stc_ref::max_binary_payload(coverN);
}

// Odhad maximální délky zprávy, kterou lze vložit  
std::size_t Method3ASAMVP::xPayloadBitsForGop(std::size_t numSlots) const
{
    if (numSlots == 0)
    {
        return 0;
    }
    const std::size_t alphaBits = static_cast<std::size_t>(std::floor(m_alpha * static_cast<Double>(numSlots)));
    const std::size_t maxBits = xMaxStcPayloadForCover(numSlots, m_stcHeight);

    return std::min(alphaBits, maxBits);
}

// Konfigurace metody: naètení zprávy ze souboru a pøíprava pro vložení
Void Method3ASAMVP::configure(const std::string& payloadFile, const std::string& outputFile)
{
    m_payloadFile = payloadFile;
    m_outputFile = outputFile;
    m_payloadOffset = 0;
    m_payloadSizeBytes = 0;
    m_originalPayloadByteCount = 0;
    m_payloadSizeBytesKnown = false;
    m_extractedBits.clear();
    m_hasGopSlotsSei = false;
    m_decoderCollectSlots = !outputFile.empty();
    m_decoderSlotLookup.clear();
    m_decoderGopSeiKeys.clear();
    m_lastEmbeddedPayloadBits = 0;
    m_decoderGopSeiPayloadBits = 0;
    xResetGopState();
    xLoadPayloadBits();
}

// Pøed vložením zprávy se do zaèátku payloadu pøidá hlavièka s délkou zprávy v bajtech
Void Method3ASAMVP::xPrependPayloadSizeHeader(UInt payloadSizeBytes)
{
    std::vector<int> withHeader;
    withHeader.reserve(M3_PAYLOAD_SIZE_HEADER_BITS + m_payloadBits.size());

    // Prvních 32 bitù je délka tajné zprávy v bajtech
    // Dekodér podle nich pozná konec zprávy
    for (Int bitPos = 31; bitPos >= 0; bitPos--)
    {
        withHeader.push_back((payloadSizeBytes >> bitPos) & 1);
    }

    withHeader.insert(withHeader.end(), m_payloadBits.begin(), m_payloadBits.end());
    m_payloadBits.swap(withHeader);
    m_payloadSizeBytes = payloadSizeBytes;
    m_originalPayloadByteCount = payloadSizeBytes;
    m_payloadSizeBytesKnown = true;
}

// Naète payload ze souboru
Void Method3ASAMVP::xLoadPayloadBits()
{
    m_payloadBits.clear();
    m_payloadSizeBytes = 0;
    m_originalPayloadByteCount = 0;
    m_payloadSizeBytesKnown = false;

    if (m_payloadFile.empty())
    {
        return;
    }

    FILE* fp = fopen(m_payloadFile.c_str(), "rb");
    if (fp == NULL)
    {
        fprintf(stderr, "Method3ASAMVP: unable to open payload file '%s'\n", m_payloadFile.c_str());
        exit(EXIT_FAILURE);
    }

    std::vector<unsigned char> payloadBytes;
    int byteVal = 0;

    while ((byteVal = fgetc(fp)) != EOF)
    {
        payloadBytes.push_back(static_cast<unsigned char>(byteVal));
    }
    fclose(fp);

    if (payloadBytes.empty())
    {
        fprintf(stderr, "Method3ASAMVP: payload file '%s' is empty\n", m_payloadFile.c_str());
        exit(EXIT_FAILURE);
    }

	//Každý bajt se pøevede na 8 bitù a uloží do m_payloadBits
    const UInt payloadSizeBytes = static_cast<UInt>(payloadBytes.size());
    for (UInt i = 0; i < payloadSizeBytes; i++)
    {
        const unsigned char b = payloadBytes[i];
        for (int bitPos = 7; bitPos >= 0; bitPos--)
        {
            m_payloadBits.push_back((b >> bitPos) & 1);
        }
    }
    xPrependPayloadSizeHeader(payloadSizeBytes);
}

// Zkrátí délku payloadu, pokud zbývá ménì bitù, než kolik by se vešlo do STC
std::size_t Method3ASAMVP::xShrinkStcPayloadToFit(std::size_t l, std::size_t remaining, std::size_t n) const
{
    if (remaining == 0)
    {
        return 0;
    }

    if (remaining < l)
    {
        const std::size_t maxSafeBits = xMaxStcPayloadForCover(n, m_stcHeight);
        return std::min(remaining, maxSafeBits);
    }
    return l;
}

// Dekoder se pokusí pøeèíst hlavièku s délkou payloadu, pokud je k dispozici dostatek bitù
Bool Method3ASAMVP::xTryParsePayloadSizeHeader()
{
    if (m_payloadSizeBytesKnown || m_extractedBits.size() < M3_PAYLOAD_SIZE_HEADER_BITS)
    {
        return m_payloadSizeBytesKnown;
    }

	// Prvních 32 bitù je délka zprávy v bajtech, od nejvyššího bitu k nejnižšímu
    UInt payloadSizeBytes = 0;
    for (UInt i = 0; i < M3_PAYLOAD_SIZE_HEADER_BITS; i++)
    {
        payloadSizeBytes = (payloadSizeBytes << 1) | static_cast<UInt>(m_extractedBits[i] & 1);
    }

    m_payloadSizeBytes = payloadSizeBytes;
    m_payloadSizeBytesKnown = true;

    fprintf(stderr,
        "Method3ASAMVP: parsed payload size header: %u bytes (%u data bits, %u stream bits total)\n",
        m_payloadSizeBytes,
        m_payloadSizeBytes * 8,
        M3_PAYLOAD_SIZE_HEADER_BITS + m_payloadSizeBytes * 8);

    return true;
}

// Kolik bitù je potøeba pøeèíst ze streamu, aby se získala celá payload vèetnì hlavièky
std::size_t Method3ASAMVP::xStreamTotalBitCount() const
{
    if (!m_payloadSizeBytesKnown)
    {
        return 0;
    }
    return M3_PAYLOAD_SIZE_HEADER_BITS + static_cast<std::size_t>(m_payloadSizeBytes) * 8;
}

// Zápis extrahovaných dat do souboru, pokud je k dispozici výstupní soubor
Void Method3ASAMVP::flushExtractedData()
{
	// Poslední GOP se zpracuje, pokud je k dispozici alespoò jeden slot
    if (!m_gopSlots.empty())
    {
        xRunExtractionForGop();
    }

    if (m_outputFile.empty())
    {
        return;
    }

    xTryParsePayloadSizeHeader();

    FILE* fp = fopen(m_outputFile.c_str(), "wb");
    if (fp == NULL)
    {
        fprintf(stderr,
            "Method3ASAMVP: unable to open output file '%s' for extracted payload\n",
            m_outputFile.c_str());
        return;
    }

    if (!m_payloadSizeBytesKnown)
    {
        fprintf(stderr,
            "Method3ASAMVP: payload size header incomplete (%zu/%u bits extracted) — no output written\n",
            m_extractedBits.size(), M3_PAYLOAD_SIZE_HEADER_BITS);
        fclose(fp);
        return;
    }

    const std::size_t dataBitLimit = static_cast<std::size_t>(m_payloadSizeBytes) * 8;
    const std::size_t availableDataBits = (m_extractedBits.size() > M3_PAYLOAD_SIZE_HEADER_BITS)
        ? (m_extractedBits.size() - M3_PAYLOAD_SIZE_HEADER_BITS) : 0;

    if (availableDataBits < dataBitLimit)
    {
        fprintf(stderr,
            "Method3ASAMVP WARNING: truncated payload (%zu/%zu data bits extracted)\n",
            availableDataBits, dataBitLimit);
    }

	// Hlavièka se pøeskoèí, protože obsahuje pouze délku zprávy
    const std::size_t bitsToWrite = std::min(dataBitLimit, availableDataBits);
    UInt              byteVal = 0;
    UInt              bitPos = 0;
    UInt              bytesWritten = 0;
    const UInt        bytesToWrite = static_cast<UInt>(bitsToWrite / 8);

    for (std::size_t i = 0; i < bitsToWrite; i++)
    {
        const std::size_t srcIdx = M3_PAYLOAD_SIZE_HEADER_BITS + i;
        byteVal = (byteVal << 1) | (m_extractedBits[srcIdx] & 1);
        bitPos++;
        if (bitPos == 8)
        {
            fputc(byteVal, fp);
            byteVal = 0;
            bitPos = 0;
            bytesWritten++;
        }
    }
    if (bitPos > 0)
    {
        byteVal <<= (8 - bitPos);
        fputc(byteVal, fp);
        bytesWritten++;
    }

    fclose(fp);

    fprintf(stderr,
        "Method3ASAMVP: wrote %u payload bytes (%zu data bits, header skipped) to '%s' "
        "(stream_extracted=%zu bits)\n",
        bytesWritten,
        bitsToWrite,
        m_outputFile.c_str(),
        m_extractedBits.size());
}

// Smaže sloty a stav pro aktuální GOP
// Pokud preserveGopSize je true, zachová se velikost GOP, jinak se resetuje na 0
Void Method3ASAMVP::xResetGopState(Bool preserveGopSize)
{
	// Nová skupina snímkù (GOP) vyžaduje reset slotù a locks, ale zachová velikost GOP, pokud je to nutné
    const UInt savedGopSize = m_gopSize;
    m_gopSlots.clear();
    m_gopFrameRedo.clear();
    m_keyToSlotIdx.clear();
    m_partitionLock.clear();
    m_interPuLock.clear();
    m_intraPuLock.clear();
    m_framesInGop = 0;
    m_gopSize = preserveGopSize ? savedGopSize : 0;
    m_pass2Active = false;
    m_pass2EmbedActive = false;
    m_gopPass1Collecting = false;
    m_partitionLockValid = false;
    m_interLockValid = false;
    m_intraLockValid = false;
    if (!preserveGopSize)
    {
        m_decoderSlotLookup.clear();
        m_decoderGopSeiKeys.clear();
        m_decoderGopSeiPayloadBits = 0;
    }
}

// Snímek se uloží do seznamu pro druhý prùchod, pokud je potøeba jej znovu kódovat
Void Method3ASAMVP::storeGopFrameRedo(TComPic* pcPic, TComPicYuv* picYuvRecOut, UInt gopId,
    const TComSlice& sliceBackup, Int sliceQP, Double lambda)
{
    Method3GopFrameRedo entry;
    entry.pic = pcPic;
    entry.picYuvRecOut = picYuvRecOut;
    entry.sliceBackup = sliceBackup;
    entry.gopId = gopId;
    entry.poc = (pcPic != NULL && pcPic->getSlice(0) != NULL) ? pcPic->getPOC() : -1;
    entry.sliceQP = sliceQP;
    entry.lambda = lambda;
    entry.pendingPass2 = true;
    m_gopFrameRedo.push_back(entry);
}

// Seznam snímkù, které je potøeba znovu kódovat v druhém prùchodu
const std::vector<Method3GopFrameRedo>& Method3ASAMVP::getGopFrameRedoList() const
{
    return m_gopFrameRedo;
}

// True, pokud je snímek stále èekající na zpracování ve druhém prùchodu
Bool Method3ASAMVP::isFramePendingForPass2(const TComPic* pcPic) const
{
    if (pcPic == NULL)
    {
        return false;
    }

    for (std::size_t i = 0; i < m_gopFrameRedo.size(); ++i)
    {
        const Method3GopFrameRedo& entry = m_gopFrameRedo[i];
        if (entry.pendingPass2 && entry.pic == pcPic)
        {
            return true;
        }
    }

    return false;
}

// Oznaèí snímek jako zpracovaný ve druhém prùchodu, aby se již znovu nekódoval
Void Method3ASAMVP::markGopFrameRedoProcessed(const TComPic* pcPic)
{
    if (pcPic == NULL)
    {
        return;
    }

    for (std::size_t i = 0; i < m_gopFrameRedo.size(); ++i)
    {
        Method3GopFrameRedo& entry = m_gopFrameRedo[i];
        if (entry.pendingPass2 && entry.pic == pcPic)
        {
            entry.pendingPass2 = false;
            return;
        }
    }
}

// Poèet snímkù jednoho GOP
Void Method3ASAMVP::setGopSize(UInt gopSize)
{
    m_gopSize = gopSize;
}

// Nový GOP smaže staré sloty. STC se spustí až když dorazí všechny snímky
Void Method3ASAMVP::beginGopPass1Collection(UInt gopSize)
{
    if (m_gopPass1Collecting)
    {
        return;
    }

    m_gopSlots.clear();
    m_keyToSlotIdx.clear();
    m_partitionLock.clear();
    m_interPuLock.clear();
    m_intraPuLock.clear();
    m_gopFrameRedo.clear();
    m_framesInGop = 0;
    m_pass2Active = false;
    m_pass2EmbedActive = false;
    m_partitionLockValid = false;
    m_interLockValid = false;
    m_intraLockValid = false;
    m_gopSize = gopSize;
    m_gopPass1Collecting = true;
}

// True, pokud je první prùchod dokonèen a smí se spoèítat STC
Bool Method3ASAMVP::isGopPass1ReadyForEmbedding() const
{
    return m_gopPass1Collecting && !m_pass2EmbedActive && m_gopSize > 0
        && m_framesInGop >= m_gopSize;
}

// Druhý prùchod dokonèen, vynuluje se pro další skupinu
Void Method3ASAMVP::onGopPass2BatchComplete()
{
    m_gopSlots.clear();
    m_keyToSlotIdx.clear();
    m_gopFrameRedo.clear();
    m_partitionLock.clear();
    m_interPuLock.clear();
    m_intraPuLock.clear();
    m_pass2SlotKeysHit.clear();
    m_framesInGop = 0;
    m_pass2Active = false;
    m_pass2EmbedActive = false;
    m_gopPass1Collecting = true;
    m_partitionLockValid = false;
    m_interLockValid = false;
    m_intraLockValid = false;
}

// Konec snímku v prvním prùchodu: uloží se dìlení blokù a pokud je to I-slice, uloží se i intra PU
Void Method3ASAMVP::onGopPass1FrameEnd(TComPic* pcPic, UInt gopId)
{
    (void)gopId;
    if (pcPic != NULL)
    {
        xFinalizePass1FrameFromFinalPicture(pcPic);
        xSnapIntraPuFromPicture(pcPic);
    }
    m_framesInGop++;
}

// Konec videa, pokud se nedokonèí celý GOP, vyprázdní se sloty a locky, protože STC se nespustí
Void Method3ASAMVP::onEncoderFlushIncompleteGop()
{
    m_gopPass1Collecting = false;
    m_pass2Active = false;
    m_pass2EmbedActive = false;

    fprintf(stderr,
        "Method3 incomplete GOP flush: frames=%u gopSize=%u slots=%zu redoFrames=%zu (cover-only, no STC)\n",
        m_framesInGop, m_gopSize, m_gopSlots.size(), m_gopFrameRedo.size());
    
    m_gopSlots.clear();
    m_keyToSlotIdx.clear();
    m_partitionLock.clear();
    m_interPuLock.clear();
    m_intraPuLock.clear();
    m_pass2SlotKeysHit.clear();
    m_partitionLockValid = false;
    m_interLockValid = false;
    m_intraLockValid = false;
}

// Konec prvního prùchodu: pokud je k dispozici dostatek slotù, spustí se STC a pøipraví se druhý prùchod
Void Method3ASAMVP::onGopPass1Complete(UInt gopSize)
{
    m_gopSize = gopSize;
    m_gopPass1Collecting = false;
    
    // STC prošlo
    if (xRunEmbeddingForGop())
    {
        xStoreGopSlotsToSei();
        m_pass2Active = true;
    }
    else
    {
        m_pass2Active = false;
    }
}

// Aktivuje druhý prùchod pro vložení zprávy do slotù
Void Method3ASAMVP::enablePass2Embed()
{
    m_pass2EmbedActive = true;
    m_pass2SlotKeysHit.clear();
}

// Uloží dìlení blokù, merge, AMVP i intra režimy z prvního prùchodu do locku
Void Method3ASAMVP::snapPartitionLockFromPicture(TComPic* pcPic)
{
    xFinalizePass1FrameFromFinalPicture(pcPic);
}

// Z hotového snímku z prvního prùchodu se projde CU strom a uloží se dìlení blokù, merge flagy, AMVP sloty a intra režimy do locku
Void Method3ASAMVP::xFinalizePass1FrameFromFinalPicture(TComPic* pcPic)
{
    if (pcPic == NULL)
    {
        return;
    }

    const UInt numCtus = pcPic->getNumberOfCtusInFrame();
    for (UInt ctuRsAddr = 0; ctuRsAddr < numCtus; ctuRsAddr++)
    {
        xWalkFinalCuTreeRec(pcPic->getCtu(ctuRsAddr), 0, 0);
    }

    m_partitionLockValid = !m_partitionLock.empty();
    m_interLockValid = !m_interPuLock.empty();
}

// Projde strom a uloží intra PU do locku, pokud je snímek I-slice
Void Method3ASAMVP::xWalkFinalCuTreeRec(TComDataCU* cu, UInt absPartIdx, UInt depth)
{
    if (cu == NULL)
    {
        return;
    }

    const TComSPS& sps = *(cu->getSlice()->getSPS());
    const UChar cuDepth = cu->getDepth(absPartIdx);
    const UInt maxDepth = sps.getLog2DiffMaxMinCodingBlockSize();

    {
        const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
        PartitionLockEntry entry;

		// Lock uzlu, druhý prùchod podle hloubky a partSize zopakuje dìlení blokù z prvního prùchodu
        entry.depth = cuDepth;
        entry.partSize = static_cast<SChar>(cu->getPartitionSize(absPartIdx));
        entry.skipFlag = cu->isInter(absPartIdx) ? cu->getSkipFlag(absPartIdx) : false;
        m_partitionLock[globalKey] = entry;
    }

    if (depth < cuDepth && depth < maxDepth)
    {
        const UInt uiQNumParts = (cu->getPic()->getNumPartitionsInCtu() >> (depth << 1)) >> 2;
        for (UInt uiPart = 0; uiPart < 4; uiPart++)
        {
            xWalkFinalCuTreeRec(cu, absPartIdx + uiPart * uiQNumParts, depth + 1);
        }
    }
	// Pokud je CU inter, uloží se do locku i AMVP sloty
    else if (cu->isInter(absPartIdx))
    {
        xSnapInterPuPartsAtLeaf(cu, absPartIdx);
        xWalkCuTreeForAmvpSlots(cu, absPartIdx, depth, true);
    }
}

// Projde strom CU a uloží AMVP sloty
Void Method3ASAMVP::xWalkCuTreeForAmvpSlots(TComDataCU* cu, UInt absPartIdx, UInt depth, Bool requireAmvpCand)
{
    if (cu == NULL)
    {
        return;
    }

    const UChar cuDepth = cu->getDepth(absPartIdx);
    const TComSPS& sps = *(cu->getSlice()->getSPS());
    const UInt maxDepth = sps.getLog2DiffMaxMinCodingBlockSize();

    if (depth < cuDepth && depth < maxDepth)
    {
        const UInt uiQNumParts = (cu->getPic()->getNumPartitionsInCtu() >> (depth << 1)) >> 2;
        for (UInt uiPart = 0; uiPart < 4; uiPart++)
        {
            xWalkCuTreeForAmvpSlots(cu, absPartIdx + uiPart * uiQNumParts, depth + 1, requireAmvpCand);
        }
    }
    else if (cu->isInter(absPartIdx))
    {
        xEnumerateAmvpSlotsAtLeaf(cu, absPartIdx, requireAmvpCand);
    }
}

// Projde všechny CTU snímku a sbírá sloty
Void Method3ASAMVP::xEnumerateAmvpSlotsFromPicture(TComPic* pcPic, Bool requireAmvpCand)
{
    if (pcPic == NULL)
    {
        return;
    }

    const UInt numCtus = pcPic->getNumberOfCtusInFrame();
    for (UInt ctuRsAddr = 0; ctuRsAddr < numCtus; ctuRsAddr++)
    {
        xWalkCuTreeForAmvpSlots(pcPic->getCtu(ctuRsAddr), 0, 0, requireAmvpCand);
    }
}

// V listu CU se projde všechny PU a uloží se do locku jejich data
Void Method3ASAMVP::xSnapInterPuPartsAtLeaf(TComDataCU* cu, UInt treeAbsPartIdx)
{
    if (cu == NULL || !cu->isInter(treeAbsPartIdx))
    {
        return;
    }

    TComDataCU subCu;
    subCu.copySubCU(cu, treeAbsPartIdx);
    subCu.m_uiNumPartition = cu->getPic()->getNumPartitionsInCtu() >> (cu->getDepth(treeAbsPartIdx) << 1);

    const UChar numParts = subCu.getNumPartitions(0);

    for (UChar partIdx = 0; partIdx < numParts; partIdx++)
    {
        UInt partAddrRel = 0;
        Int  roiWidth = 0;
        Int  roiHeight = 0;
        subCu.getPartIndexAndSize(partIdx, partAddrRel, roiWidth, roiHeight);
        const UInt absPuPartIdx = treeAbsPartIdx + partAddrRel;
        const Bool mergeFlag = cu->getMergeFlag(absPuPartIdx);
        const UInt mergeIndex = cu->getMergeIndex(absPuPartIdx);
        const UInt interDir = cu->getInterDir(absPuPartIdx);

        InterPuLockEntry entry;
        entry.depth = cu->getDepth(treeAbsPartIdx);
        entry.mergeFlag = mergeFlag;
        entry.mergeIndex = mergeIndex;
        entry.interDir = interDir;
        for (UInt rpl = 0; rpl < NUM_REF_PIC_LIST_01; rpl++)
        {
            TComDataCU::getMvField(cu, absPuPartIdx, RefPicList(rpl), entry.mvField[rpl]);
            entry.mvd[rpl] = cu->getCUMvField(RefPicList(rpl))->getMvd(absPuPartIdx);
            entry.mvpIdx[rpl] = cu->getMVPIdx(RefPicList(rpl), absPuPartIdx);
            entry.mvpNum[rpl] = cu->getMVPNum(RefPicList(rpl), absPuPartIdx);
        }

        m_interPuLock[xGlobalPuKey(cu, absPuPartIdx)] = entry;
    }
}

// V listu CU se projde všechny PU a uloží se do locku AMVP sloty
Void Method3ASAMVP::xEnumerateAmvpSlotsAtLeaf(TComDataCU* cu, UInt treeAbsPartIdx, Bool requireAmvpCand)
{
    if (cu == NULL || !cu->isInter(treeAbsPartIdx))
    {
        return;
    }

    TComDataCU subCu;
    subCu.copySubCU(cu, treeAbsPartIdx);
    subCu.m_uiNumPartition = cu->getPic()->getNumPartitionsInCtu() >> (cu->getDepth(treeAbsPartIdx) << 1);

    const UChar numParts = subCu.getNumPartitions(0);

    for (UChar partIdx = 0; partIdx < numParts; partIdx++)
    {
        UInt partAddrRel = 0;
        Int  roiWidth = 0;
        Int  roiHeight = 0;
        subCu.getPartIndexAndSize(partIdx, partAddrRel, roiWidth, roiHeight);
        const UInt absPuPartIdx = treeAbsPartIdx + partAddrRel;
        
        // Merge index se nemìní
        if (cu->getMergeFlag(absPuPartIdx))
        {
            continue;
        }

        const UInt interDirAtPu = cu->getInterDir(absPuPartIdx);
        for (UInt rpl = 0; rpl < NUM_REF_PIC_LIST_01; rpl++)
        {
            if (interDirAtPu & (1 << rpl))
            {
                xEnumerateAmvpSlotAtPu(cu, absPuPartIdx, partIdx, partAddrRel, RefPicList(rpl), requireAmvpCand);
            }
        }
    }
}

// Z jedné èásti a jednoho seznamu referencí udìlá slot, když jsou kandidáti dva
Void Method3ASAMVP::xEnumerateAmvpSlotAtPu(TComDataCU* cu, UInt absPuPartIdx, UInt partIdx, UInt partAddrRel, RefPicList refList, Bool requireAmvpCand)
{
    if (cu == NULL)
    {
        return;
    }

    const Int mvpIdx = cu->getMVPIdx(refList, absPuPartIdx);
    const Int mvpNum = cu->getMVPNum(refList, absPuPartIdx);
    TComCUMvField* const pcMvField = cu->getCUMvField(refList);

	// Ménì než dva kandidáti: nelze vložit bit, slot se neuloží
    if (mvpIdx < 0 || mvpNum < 2)
    {
        return;
    }

    if (pcMvField == NULL)
    {
        return;
    }

    const Int refIdx = pcMvField->getRefIdx(absPuPartIdx);
    if (refIdx < 0)
    {
        return;
    }

    TComDataCU subCu;
    const UInt treeAbsPartIdx = absPuPartIdx - partAddrRel;
    subCu.copySubCU(cu, treeAbsPartIdx);
    subCu.m_uiNumPartition = cu->getPic()->getNumPartitionsInCtu() >> (cu->getDepth(treeAbsPartIdx) << 1);

    AMVPInfo amvpInfo;

    // Znovu sestavení AMVP seznamu
    // Kodér i dekodér musí vidìt stejné dva vektory
    subCu.fillMvpCand(partIdx, partAddrRel, refList, refIdx, &amvpInfo);
    
    // Slot vznikne jen když jsou dva kandidáti (je jeden nemùže nést bit)
    if (requireAmvpCand && amvpInfo.iN < 2)
    {
        return;
    }

    const uint64_t globalKey = xGlobalSlotKey(cu, absPuPartIdx, refList);
    SamvpSlotRecord rec;
    rec.cu = cu;
    rec.absPartIdx = absPuPartIdx;
    rec.treeAbsPartIdx = treeAbsPartIdx;
    rec.partIdx = partIdx;
    rec.refList = refList;
    rec.coverIdx = mvpIdx;
    rec.stegoIdx = mvpIdx;
    rec.mvFinal = pcMvField->getMv(absPuPartIdx);
    rec.mvCand[0] = (amvpInfo.iN > 0) ? amvpInfo.m_acMvCand[0] : TComMv(0, 0);
    rec.mvCand[1] = (amvpInfo.iN > 1) ? amvpInfo.m_acMvCand[1] : TComMv(0, 0);
    rec.mvdCover = pcMvField->getMvd(absPuPartIdx);
    rec.mvpNum = static_cast<UInt>(mvpNum);
    rec.rhoFlip = requireAmvpCand ? xComputeRho(rec.mvCand[0], rec.mvCand[1], rec.mvFinal) : 0.0;
    rec.globalKey = globalKey;

    std::map<uint64_t, Int>::iterator it = m_keyToSlotIdx.find(globalKey);

    // Dekoder øadí podle SEI
    if (m_decoderCollectSlots)
    {
        m_decoderSlotLookup[globalKey] = rec;
        return;
    }
    if (it != m_keyToSlotIdx.end())
    {
        m_gopSlots[static_cast<size_t>(it->second)] = rec;
    }
    else
    {
        m_keyToSlotIdx[globalKey] = static_cast<Int>(m_gopSlots.size());
        m_gopSlots.push_back(rec);
    }
}

// Druhý prùchod se ptá, jestli je CU uzamèené a zda se má rozdìlit
Bool Method3ASAMVP::queryLockedCuSplit(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, Bool bBoundary, Bool& rShouldSplit) const
{
    if (!isPass2PartitionLocked() || cu == NULL)
    {
        return false;
    }

    const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
    std::map<uint64_t, PartitionLockEntry>::const_iterator it = m_partitionLock.find(globalKey);
    if (it == m_partitionLock.end())
    {
        return false;
    }

    const TComSPS& sps = *(cu->getSlice()->getSPS());

	// Na oktraji snímku se CU musí rozdìlit
    if (bBoundary)
    {
        rShouldSplit = true;
    }
    else
    {
        rShouldSplit = (uiDepth < it->second.depth)
            && (uiDepth < sps.getLog2DiffMaxMinCodingBlockSize());
    }
    return true;
}

// Povolí jen velikost èásti která byla zvolena v prvním prùchodu
Bool Method3ASAMVP::queryLockedPartSize(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, PartSize trialSize, Bool& rAllow) const
{
    if (!isPass2PartitionLocked() || cu == NULL)
    {
        return false;
    }

    const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
    std::map<uint64_t, PartitionLockEntry>::const_iterator it = m_partitionLock.find(globalKey);
    if (it == m_partitionLock.end())
    {
        return false;
    }

    if (uiDepth != it->second.depth)
    {
        return false;
    }

    rAllow = (trialSize == static_cast<PartSize>(it->second.partSize));
    return true;
}

// Povolí merge nebo AMVP, podle toho co bylo zvoleno v prvním prùchodu
Bool Method3ASAMVP::queryLockedInterPredTrial(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, Bool trialIsMerge, Bool& rAllow, UInt& rLockedMergeIndex) const
{
    if (!isPass2EmbeddingActive() || !m_interLockValid || cu == NULL)
    {
        return false;
    }

    const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
    std::map<uint64_t, InterPuLockEntry>::const_iterator it = m_interPuLock.find(globalKey);
    if (it == m_interPuLock.end())
    {
        return false;
    }

    if (uiDepth != it->second.depth)
    {
        return false;
    }

    const InterPuLockEntry& entry = it->second;

    // První prùchod zvolil merge
    if (trialIsMerge)
    {
        rAllow = entry.mergeFlag;
        if (rAllow)
        {
            rLockedMergeIndex = entry.mergeIndex;
        }
    }
	// První prùchod zvolil AMVP
    else
    {
        rAllow = !entry.mergeFlag;
    }

    return true;
}

// Lock inter bloku z prvního prùchodu. Druhý prùchod nesmí zvolit jiný merge nebo AMVP
Bool Method3ASAMVP::queryLockedInterPu(const TComDataCU* cu, UInt absPartIdx, UInt partIdx,
    Bool& rMergeFlag, UInt& rMergeIndex, UInt& rInterDir,
    TComMvField rMvField[NUM_REF_PIC_LIST_01], Int rMvpIdx[NUM_REF_PIC_LIST_01],
    Int rMvpNum[NUM_REF_PIC_LIST_01], TComMv rMvd[NUM_REF_PIC_LIST_01]) const
{
    (void)partIdx;
    if (!isPass2EmbeddingActive() || !m_interLockValid || cu == NULL)
    {
        return false;
    }

    const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
    std::map<uint64_t, InterPuLockEntry>::const_iterator it = m_interPuLock.find(globalKey);
    if (it == m_interPuLock.end())
    {
        return false;
    }

    const InterPuLockEntry& entry = it->second;

	// Druhý prùchod musí dodržet merge flag, merge index a interDir z prvního prùchodu
    rMergeFlag = entry.mergeFlag;
    rMergeIndex = entry.mergeIndex;
    rInterDir = entry.interDir;

    for (UInt rpl = 0; rpl < NUM_REF_PIC_LIST_01; rpl++)
    {
        rMvField[rpl] = entry.mvField[rpl];
        rMvd[rpl] = entry.mvd[rpl];
        rMvpIdx[rpl] = entry.mvpIdx[rpl];
        rMvpNum[rpl] = entry.mvpNum[rpl];
    }

    return true;
}

// Vrátí intra blok z prvního prùchodu, vèetnì  režimu jasu a barvy
Bool Method3ASAMVP::queryLockedIntraPu(const TComDataCU* cu, UInt absPartIdx,
    UInt& rPartSize, UInt& rPredMode, UInt& rDepth,
    UInt& rIntraDirLuma, UInt& rIntraDirChroma) const
{
    if (!isPass2EmbeddingActive() || !m_intraLockValid || cu == NULL)
    {
        return false;
    }

    const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
    std::map<uint64_t, IntraPuLockEntry>::const_iterator it = m_intraPuLock.find(globalKey);
    if (it == m_intraPuLock.end() || !it->second.isIntra || it->second.depth != cu->getDepth(absPartIdx))
    {
        return false;
    }

    const IntraPuLockEntry& entry = it->second;
    rPartSize = static_cast<UInt>(entry.partSize);
    rPredMode = static_cast<UInt>(entry.predMode);
    rDepth = static_cast<UInt>(entry.depth);
    rIntraDirLuma = static_cast<UInt>(entry.intraDirLuma);
    rIntraDirChroma = static_cast<UInt>(entry.intraDirChroma);
    return true;
}

// Ve druhém prùchodu pøepíše intra režim na hodnotu z prvního prùchodu, pokud je CU uzamèené
Bool Method3ASAMVP::onIntraModeEvaluated(TComDataCU* cu, UInt absPartIdx,
    UInt partIdx, UInt origMode, UInt& forcedMode)
{
    (void)partIdx;
    (void)origMode;
    if (!isPass2EmbeddingActive() || !m_intraLockValid || cu == NULL)
    {
        return false;
    }

    const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
    std::map<uint64_t, IntraPuLockEntry>::const_iterator it = m_intraPuLock.find(globalKey);
    if (it == m_intraPuLock.end() || !it->second.isIntra)
    {
        return false;
    }

    forcedMode = static_cast<UInt>(it->second.intraDirLuma);
    return true;
}

// Projde snímek a uloží všechny intra bloky
Void Method3ASAMVP::xSnapIntraPuFromPicture(TComPic* pcPic)
{
    if (pcPic == NULL)
    {
        return;
    }
    const UInt numCtus = pcPic->getNumberOfCtusInFrame();

    for (UInt ctuRsAddr = 0; ctuRsAddr < numCtus; ctuRsAddr++)
    {
        xSnapIntraPuFromCu(pcPic->getCtu(ctuRsAddr), 0, 0);
    }
    m_intraLockValid = !m_intraPuLock.empty();
}

// Uloží intra blok do locku 
Void Method3ASAMVP::xSnapIntraPuFromCu(TComDataCU* cu, UInt absPartIdx, UInt depth)
{
    if (cu == NULL)
    {
        return;
    }


    const UChar cuDepth = static_cast<UChar>(cu->getDepth(absPartIdx));
    const TComSPS& sps = *(cu->getSlice()->getSPS());
    if (depth < cuDepth && depth < sps.getLog2DiffMaxMinCodingBlockSize())
    {
        const UInt uiQNumParts = (cu->getPic()->getNumPartitionsInCtu() >> (depth << 1)) >> 2;
        for (UInt uiPart = 0; uiPart < 4; uiPart++)
        {
            xSnapIntraPuFromCu(cu, absPartIdx + uiPart * uiQNumParts, depth + 1);
        }
        return;
    }

    if (!cu->isIntra(absPartIdx))
    {
        return;
    }

    const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
    IntraPuLockEntry entry;
    entry.depth = cuDepth;
    entry.partSize = static_cast<SChar>(cu->getPartitionSize(absPartIdx));
    entry.predMode = static_cast<SChar>(cu->getPredictionMode(absPartIdx));
    entry.isIntra = true;
    entry.intraDirLuma = static_cast<UChar>(cu->getIntraDir(CHANNEL_TYPE_LUMA, absPartIdx));
    entry.intraDirChroma = static_cast<UChar>(cu->getIntraDir(CHANNEL_TYPE_CHROMA, absPartIdx));
    m_intraPuLock[globalKey] = entry;
}

// Zapíše intra blok z locku do CU, pokud je uzamèený
Void Method3ASAMVP::xApplyIntraPuLockRec(TComDataCU* cu, UInt absPartIdx, UInt depth)
{
    if (cu == NULL || !m_intraLockValid)
    {
        return;
    }

    const uint64_t globalKey = xGlobalPuKey(cu, absPartIdx);
    std::map<uint64_t, IntraPuLockEntry>::const_iterator it = m_intraPuLock.find(globalKey);
    if (it != m_intraPuLock.end())
    {
        const IntraPuLockEntry& entry = it->second;
        cu->setDepth(absPartIdx, entry.depth);
        cu->setPartitionSize(absPartIdx, static_cast<PartSize>(entry.partSize));
        cu->setPredModeSubParts(static_cast<PredMode>(entry.predMode), absPartIdx, entry.depth);
        
        if (entry.isIntra)
        {
            cu->setIntraDirSubParts(CHANNEL_TYPE_LUMA, entry.intraDirLuma, absPartIdx, entry.depth);
            cu->setIntraDirSubParts(CHANNEL_TYPE_CHROMA, entry.intraDirChroma, absPartIdx, entry.depth);
        }
    }

    const UChar cuDepth = cu->getDepth(absPartIdx);
    const TComSPS& sps = *(cu->getSlice()->getSPS());
    if (depth < cuDepth && depth < sps.getLog2DiffMaxMinCodingBlockSize())
    {
        const UInt uiQNumParts = (cu->getPic()->getNumPartitionsInCtu() >> (depth << 1)) >> 2;
        for (UInt uiPart = 0; uiPart < 4; uiPart++)
        {
            xApplyIntraPuLockRec(cu, absPartIdx + uiPart * uiQNumParts, depth + 1);
        }
    }
}

// Zapíše zamèené intra režimy z prvního prùchodu do CU snímku
Void Method3ASAMVP::applyIntraPuLockToPicture(TComPic* pcPic)
{
    if (pcPic == NULL || !m_intraLockValid)
    {
        return;
    }

    const UInt numCtus = pcPic->getNumberOfCtusInFrame();
    for (UInt ctuRsAddr = 0; ctuRsAddr < numCtus; ctuRsAddr++)
    {
        xApplyIntraPuLockRec(pcPic->getCtu(ctuRsAddr), 0, 0);
    }
}

// V listu zapíše složené inter PU z prvního prùchodu do CU snímku
Void Method3ASAMVP::xApplyInterPuAtLeaf(TComDataCU* cu, UInt treeAbsPartIdx)
{
    if (cu == NULL || !m_interLockValid || !cu->isInter(treeAbsPartIdx))
    {
        return;
    }

    TComDataCU subCu;
    subCu.copySubCU(cu, treeAbsPartIdx);
    subCu.m_uiNumPartition = cu->getPic()->getNumPartitionsInCtu() >> (cu->getDepth(treeAbsPartIdx) << 1);

    const UChar numParts = subCu.getNumPartitions(0);
    const PartSize partSize = cu->getPartitionSize(treeAbsPartIdx);
    const UInt cuDepth = cu->getDepth(treeAbsPartIdx);

    if (m_partitionLockValid)
    {
        const uint64_t partKey = xGlobalPuKey(cu, treeAbsPartIdx);
        std::map<uint64_t, PartitionLockEntry>::const_iterator pit = m_partitionLock.find(partKey);
        if (pit != m_partitionLock.end())
        {
            cu->setSkipFlagSubParts(pit->second.skipFlag, treeAbsPartIdx, cuDepth);
        }
    }

    for (UChar partIdx = 0; partIdx < numParts; partIdx++)
    {
        UInt partAddrRel = 0;
        Int  roiWidth = 0;
        Int  roiHeight = 0;
        subCu.getPartIndexAndSize(partIdx, partAddrRel, roiWidth, roiHeight);
        const UInt absPuPartIdx = treeAbsPartIdx + partAddrRel;

        const uint64_t globalKey = xGlobalPuKey(cu, absPuPartIdx);
        std::map<uint64_t, InterPuLockEntry>::const_iterator it = m_interPuLock.find(globalKey);
        if (it == m_interPuLock.end())
        {
            continue;
        }

        const InterPuLockEntry& entry = it->second;
        cu->setMergeFlagSubParts(entry.mergeFlag, absPuPartIdx, partIdx, cuDepth);
        if (entry.mergeFlag)
        {
            cu->setMergeIndexSubParts(entry.mergeIndex, absPuPartIdx, partIdx, cuDepth);
        }

        cu->setInterDirSubParts(entry.interDir, absPuPartIdx, partIdx, cuDepth);
        cu->getCUMvField(REF_PIC_LIST_0)->setAllMvField(entry.mvField[0], partSize, absPuPartIdx, cuDepth, partIdx);
        cu->getCUMvField(REF_PIC_LIST_1)->setAllMvField(entry.mvField[1], partSize, absPuPartIdx, cuDepth, partIdx);
        
        if (!entry.mergeFlag)
        {
            for (UInt rpl = 0; rpl < NUM_REF_PIC_LIST_01; rpl++)
            {
                if (entry.interDir & (1 << rpl))
                {
                    const RefPicList refList = RefPicList(rpl);
                    cu->setMVPIdxSubParts(entry.mvpIdx[rpl], refList, absPuPartIdx, partIdx, cuDepth);
                    cu->setMVPNumSubParts(entry.mvpNum[rpl], refList, absPuPartIdx, partIdx, cuDepth);
                    cu->getCUMvField(refList)->setAllMvd(entry.mvd[rpl], partSize, absPuPartIdx, cuDepth, partIdx);
                }
            }
        }
    }
}

// Zapíše uložené inter bloky do stromu CU snímku
Void Method3ASAMVP::xApplyInterPuLockRec(TComDataCU* cu, UInt absPartIdx, UInt depth)
{
    if (cu == NULL || !m_interLockValid)
    {
        return;
    }

    const UChar cuDepth = cu->getDepth(absPartIdx);
    const TComSPS& sps = *(cu->getSlice()->getSPS());
    const UInt maxDepth = sps.getLog2DiffMaxMinCodingBlockSize();

    if (depth < cuDepth && depth < maxDepth)
    {
        const UInt uiQNumParts = (cu->getPic()->getNumPartitionsInCtu() >> (depth << 1)) >> 2;
        for (UInt uiPart = 0; uiPart < 4; uiPart++)
        {
            xApplyInterPuLockRec(cu, absPartIdx + uiPart * uiQNumParts, depth + 1);
        }
    }
    else if (cu->isInter(absPartIdx))
    {
        xApplyInterPuAtLeaf(cu, absPartIdx);
    }
}

// Zapíše zamèené inter bloky z prvního prùchodu do CU snímku
Void Method3ASAMVP::applyInterPuLockToPicture(TComPic* pcPic)
{
    if (pcPic == NULL || !m_interLockValid)
    {
        return;
    }

    const UInt numCtus = pcPic->getNumberOfCtusInFrame();
    for (UInt ctuRsAddr = 0; ctuRsAddr < numCtus; ctuRsAddr++)
    {
        xApplyInterPuLockRec(pcPic->getCtu(ctuRsAddr), 0, 0);
    }
}

// Pøipraví SEI: kolik bitù bylo vloženo do GOP a adresy slotù
// Dekodér musí øadit stejnì, protože matice závisí na poøadí
Void Method3ASAMVP::xStoreGopSlotsToSei()
{
    m_gopSlotsSei = SamvpGopSlots_SEI();
    m_gopSlotsSei.payload_bits_this_gop = m_lastEmbeddedPayloadBits;
    m_gopSlotsSei.slot_keys.reserve(m_gopSlots.size());

    for (std::size_t i = 0; i < m_gopSlots.size(); i++)
    {
        m_gopSlotsSei.slot_keys.push_back(m_gopSlots[i].globalKey);
    }
    std::sort(m_gopSlotsSei.slot_keys.begin(), m_gopSlotsSei.slot_keys.end());
    m_hasGopSlotsSei = !m_gopSlotsSei.slot_keys.empty() && m_lastEmbeddedPayloadBits > 0;
}

// Pøedá koderu SEI s adresami slotù a délkou vložené zprávy
SEIUserDataUnregistered* Method3ASAMVP::takeGopSlotsSEI()
{
    if (!m_hasGopSlotsSei)
    {
        return NULL;
    }
    m_hasGopSlotsSei = false;
    return m_gopSlotsSei.createUserDataSEI();
}

// Dekoder hledá ve snímku SEI s adresami slotù a délkou vložené zprávy
Void Method3ASAMVP::xTryLoadGopSlotsSeiFromPicture(TComPic* pcPic)
{
    if (pcPic == NULL)
    {
        return;
    }

    SamvpGopSlots_SEI sei;
    if (!SamvpGopSlots_SEI::parseFromSEIMessages(pcPic->getSEIs(), sei))
    {
        return;
    }

    m_decoderGopSeiKeys = sei.slot_keys;
    m_decoderGopSeiPayloadBits = sei.payload_bits_this_gop;
}

// Složí sloty v poøadí podle SEI, Chybìjicí adresa slotu je varování, ale ne chyba
Bool Method3ASAMVP::xBuildDecoderGopSlotsFromSei()
{
    if (m_decoderGopSeiKeys.empty())
    {
        return false;
    }

    m_gopSlots.clear();
    m_gopSlots.reserve(m_decoderGopSeiKeys.size());
    std::size_t missing = 0;
    for (std::size_t i = 0; i < m_decoderGopSeiKeys.size(); i++)
    {
        const uint64_t key = m_decoderGopSeiKeys[i];
        std::map<uint64_t, SamvpSlotRecord>::const_iterator it = m_decoderSlotLookup.find(key);
        
		// Adresa ze SEI nebyla nalezena v dekodovaném GOP
        if (it == m_decoderSlotLookup.end())
        {
            missing++;
            fprintf(stderr,
                "Method3ASAMVP decoder WARNING: SEI slot key %llu not found in decoded GOP\n",
                static_cast<unsigned long long>(key));
            continue;
        }
        m_gopSlots.push_back(it->second);
    }

    if (m_gopSlots.empty())
    {
        fprintf(stderr, "Method3ASAMVP decoder: SEI slot keys produced empty GOP slot list\n");
        return false;
    }
    if (missing > 0)
    {
        fprintf(stderr,
            "Method3ASAMVP decoder WARNING: %zu/%zu SEI slot keys missing (topology drift)\n",
            missing, m_decoderGopSeiKeys.size());
        return false;
    }

    return true;
}

// Sloty se seøadí podle adresy globalKey
Bool Method3ASAMVP::xRunEmbeddingForGop()
{
    const std::size_t n = m_gopSlots.size();
    if (n == 0)
    {
        return false;
    }

	// Poøadí slotù musí být stejné pro kodér i dekodér, protože matice závisí na poøadí
    std::sort(m_gopSlots.begin(), m_gopSlots.end(),
        [](const SamvpSlotRecord& a, const SamvpSlotRecord& b)
        {
            return a.globalKey < b.globalKey;
        });

    m_keyToSlotIdx.clear();
    for (size_t i = 0; i < m_gopSlots.size(); i++)
    {
        m_keyToSlotIdx[m_gopSlots[i].globalKey] = static_cast<Int>(i);
		// Výchozí stegoIdx je stejný jako coverIdx
		// Cena prohození je rhoFlip
        m_gopSlots[i].stegoIdx = m_gopSlots[i].coverIdx;
        m_gopSlots[i].rhoFlip = xComputeRho(m_gopSlots[i].mvCand[0], m_gopSlots[i].mvCand[1], m_gopSlots[i].mvFinal);
    }

    const std::size_t maxSafeBits = xMaxStcPayloadForCover(n, m_stcHeight);
    std::size_t l = xPayloadBitsForGop(n);
    if (l == 0)
    {
        return false;
    }

    const std::size_t remaining = (m_payloadOffset < m_payloadBits.size())
        ? (m_payloadBits.size() - m_payloadOffset) : 0;
    if (remaining == 0)
    {
        return false;
    }
    // Když ve zprávì zbývá ménì bitù, než kolik by se do GOP vešlo, délka se zkrátí
    // Jinak by uprostøed zprávy zùstala díra
    if (remaining < l)
    {
        const std::size_t reduced = xShrinkStcPayloadToFit(l, remaining, n);
        l = reduced;
        if (l == 0)
        {
            return false;
        }
    }

    std::vector<uint8_t> cover(n);
    std::vector<double>  costs(n);
    std::vector<uint8_t> payload(l);
    for (std::size_t i = 0; i < n; i++)
    {
        cover[i] = static_cast<uint8_t>(m_gopSlots[i].coverIdx & 1);
        costs[i] = m_gopSlots[i].rhoFlip;
    }
    for (std::size_t i = 0; i < l; i++)
    {
        payload[i] = static_cast<uint8_t>(m_payloadBits[m_payloadOffset + i] & 1);
    }

    fprintf(stderr,
        "Method3ASAMVP: STC embed n=%zu l=%zu height=%u max_safe=%zu\n",
        n, l, m_stcHeight, maxSafeBits);
    fflush(stderr);
    
    const stc_ref::BinaryEmbedResult result = stc_ref::binary_embed(cover, costs, payload, m_stcHeight);
    if (!result.ok)
    {
        fprintf(stderr,
            "Method3ASAMVP: STC encode failed for GOP (n=%zu l=%zu max_safe=%zu)\n",
            n, l, maxSafeBits);
        return false;
    }

    // Ještì v kodéru se ovìøí, že ze zapsaných bitù vyjde pùvodní zpráva
    // Kdyby ne, druhý prùchod by uložil zprávu, kterou dekodér nepøeète
    const std::vector<uint8_t> syndromeCheck = stc_ref::binary_extract(result.stego, l, m_stcHeight);
    if (syndromeCheck.size() != l)
    {
        fprintf(stderr, "Method3ASAMVP WARNING: STC round-trip extract length mismatch\n");
    }
    else
    {
        for (std::size_t i = 0; i < l; i++)
        {
            if ((syndromeCheck[i] & 1) != payload[i])
            {
                fprintf(stderr, "Method3ASAMVP WARNING: STC round-trip mismatch at bit %zu\n", i);
                break;
            }
        }
    }

    for (std::size_t i = 0; i < n; i++)
    {
        // Parita ze STC
        m_gopSlots[i].stegoIdx = result.stego[i] & 1;
    }
    m_payloadOffset += l;
    m_lastEmbeddedPayloadBits = static_cast<UInt>(l);
    return true;
}

// zpráva se ète pøímo z parit indexù slotù, které dekodér našel v GOP
// Délka l je ze SEI
Void Method3ASAMVP::xRunExtractionForGop()
{
    if (m_gopSlots.empty())
    {
        return;
    }

    std::sort(m_gopSlots.begin(), m_gopSlots.end(),
        [](const SamvpSlotRecord& a, const SamvpSlotRecord& b)
        {
            return a.globalKey < b.globalKey;
        });

    const std::size_t n = m_gopSlots.size();

    xTryParsePayloadSizeHeader();

    const std::size_t streamTotalBits = xStreamTotalBitCount();

	// Zpráva už je celá pøeètena, další GOP už se neète
    if (m_payloadSizeBytesKnown && m_extractedBits.size() >= streamTotalBits)
    {
        xResetGopState(true);
        return;
    }

    if (m_decoderGopSeiPayloadBits == 0)
    {
        xResetGopState(true);
        return;
    }

    const std::size_t l = static_cast<std::size_t>(m_decoderGopSeiPayloadBits);
    if (l > n)
    {
        fprintf(stderr,
            "Method3ASAMVP decoder: SEI l=%zu > slot count n=%zu -- extract aborted\n", l, n);
        xResetGopState(true);
        return;
    }

    std::vector<uint8_t> stego(n);
    for (std::size_t i = 0; i < n; i++)
    {
		// Parita ze slotu, která byla vložena do GOP
        stego[i] = static_cast<uint8_t>(m_gopSlots[i].stegoIdx & 1);
    }

    const std::vector<uint8_t> payload = stc_ref::binary_extract(stego, l, m_stcHeight);
    if (payload.size() != l)
    {
        fprintf(stderr, "Method3ASAMVP decoder: syndrome length mismatch\n");
        xResetGopState(true);
        return;
    }

    for (std::size_t i = 0; i < l; i++)
    {
        m_extractedBits.push_back(payload[i] & 1);
    }

    xTryParsePayloadSizeHeader();
    xResetGopState(true);
}

// Ve druhém prùchodu najde slot podle adresy globalKey a pokud je nalezen, aplikuje stegoIdx do CU
Void Method3ASAMVP::xCollectAmvpSlotForRefList(TComDataCU* cu, UInt absPartIdx, RefPicList refList, Bool isEncoder)
{
    if (cu == NULL || !cu->isInter(absPartIdx) || cu->getMergeFlag(absPartIdx))
    {
        return;
    }

    const UInt interDir = cu->getInterDir(absPartIdx);
    if (!(interDir & (1 << refList)))
    {
        return;
    }

    const Int mvpIdx = cu->getMVPIdx(refList, absPartIdx);
    const Int mvpNum = cu->getMVPNum(refList, absPartIdx);
    if (mvpIdx < 0 || mvpNum < 2)
    {
        return;
    }

    TComCUMvField* pcMvField = cu->getCUMvField(refList);
    if (pcMvField == NULL)
    {
        return;
    }

    const Int refIdx = pcMvField->getRefIdx(absPartIdx);
    if (refIdx < 0)
    {
        return;
    }

    AMVPInfo* pcAmvpInfo = pcMvField->getAMVPInfo();
    if (pcAmvpInfo == NULL || pcAmvpInfo->iN < 2)
    {
        return;
    }

    const uint64_t globalKey = xGlobalSlotKey(cu, absPartIdx, refList);

    if (isEncoder && !isPass2EmbeddingActive())
    {
        return;
    }

    if (isEncoder && isPass2EmbeddingActive())
    {
        std::map<uint64_t, Int>::const_iterator it = m_keyToSlotIdx.find(globalKey);
        if (it == m_keyToSlotIdx.end())
        {
            return;
        }
        m_pass2SlotKeysHit[globalKey] = true;
        const SamvpSlotRecord& rec = m_gopSlots[static_cast<size_t>(it->second)];
        xApplyStegoIdxToCu(cu, absPartIdx, refList, rec);
        return;
    }
}

// Zapíše do bloku index ze STC a pøepoète MVD a MV 
Void Method3ASAMVP::xApplyStegoIdxToCu(TComDataCU* cu, UInt absPartIdx, RefPicList refList, const SamvpSlotRecord& rec)
{
	// Index se nemìní, protože slot nebyl vybrán pro vložení bitu
    if (rec.stegoIdx < 0 || rec.stegoIdx == rec.coverIdx)
    {
        return;
    }

    const UInt stegoIdx = static_cast<UInt>(rec.stegoIdx & 1);
    const UInt partIdx = rec.partIdx;
    const UInt absPuPartIdx = absPartIdx;
    const PartSize partSize = cu->getPartitionSize(0);
    const UInt depth = cu->getDepth(0);

    TComCUMvField* const mvField = cu->getCUMvField(refList);
    if (mvField == NULL)
    {
        return;
    }

    // Výsledný vektor pohybu je stejný jako v prvním prùchodu, ale prediktor MVD vychází z aktuálního AMVP kandidáta v Pass 2
    AMVPInfo* const pcLiveAmvpInfo = mvField->getAMVPInfo();
    const TComMv mvPred = (pcLiveAmvpInfo != NULL && static_cast<Int>(stegoIdx) < pcLiveAmvpInfo->iN)
        ? pcLiveAmvpInfo->m_acMvCand[stegoIdx]
        : rec.mvCand[stegoIdx];
    const TComMv mvTarget = rec.mvFinal;
    const TComMv newMvd = mvTarget - mvPred;

    cu->setMVPIdxSubParts(static_cast<Int>(stegoIdx), refList, absPuPartIdx, partIdx, depth);
    cu->getCUMvField(refList)->setAllMvd(newMvd, partSize, absPuPartIdx, 0, partIdx);
    cu->getCUMvField(refList)->setAllMv(mvTarget, partSize, absPuPartIdx, 0, partIdx);
}

// Po volbì pohybového vektoru se ve druhém prùchodu
Void Method3ASAMVP::onMotionVectorDecided(TComDataCU* cu, UInt absPartIdx, Bool isEncoder)
{
    if (cu == NULL || !isEncoder)
    {
        return;
    }

    if (!isPass2EmbeddingActive())
    {
        return;
    }

	// Merge a intra sem nepatøí, vkládání bìží jen ve druhém prùchodu
    if (!cu->isInter(absPartIdx) || cu->getMergeFlag(absPartIdx))
    {
        return;
    }

    const UInt interDir = cu->getInterDir(absPartIdx);
    for (UInt rpl = 0; rpl < NUM_REF_PIC_LIST_01; rpl++)
    {
        if (interDir & (1 << rpl))
        {
            xCollectAmvpSlotForRefList(cu, absPartIdx, RefPicList(rpl), isEncoder);
        }
    }
}

// Vkládá se po GOP, ne po snímku, protože sloty se øadí podle SEI - tady se nic nedìje
Void Method3ASAMVP::onBeginEmbedding(TComPic* pcPic)
{
    (void)pcPic;
}

// Diagnostika
Void Method3ASAMVP::logEmbeddingDiagnostics(TComPic* pcPic, const char* label)
{
    (void)pcPic;
    (void)label;
}

// Dekodér skládá sloty a po posledním snímku GOP zprávu vytáhne
Void Method3ASAMVP::processPicture(TComPic* pcPic, Bool isEncoder)
{
    if (pcPic == NULL)
    {
        return;
    }

    // Jestli je koder
    if (isEncoder)
    {
        return;
    }

	// Nejdøív sloty z GOP podle SEI, pak se z nich ète zpráva
    xEnumerateAmvpSlotsFromPicture(pcPic, true);
    xTryLoadGopSlotsSeiFromPicture(pcPic);
    m_framesInGop++;


	// Stejný poèet snímkù v GOP jako v kodéru, pak se spustí extrakce zprávy
    if (m_gopSize > 0 && m_framesInGop >= m_gopSize)
    {
        if (xBuildDecoderGopSlotsFromSei())
        {
            xRunExtractionForGop();
        }
        m_decoderSlotLookup.clear();
        m_decoderGopSeiKeys.clear();
        m_decoderGopSeiPayloadBits = 0;
        xResetGopState(true);
    }
}
