/** \file     Method1DCT_DST.cpp
    \brief    Implementace metody 1A: DCT/DST-based error-propagation-free data hiding pro HEVC intra snímky
*/

#include "Method1DCT_DST.h"
#include "TComPic.h"
#include "TComTU.h"
#include "TComTrQuant.h"
#include "TComRom.h"
#include "TComChromaFormat.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <limits>
#include <algorithm>

//! \ingroup TLibCommon
//! \{

// Sousední bloky (pomocné funkce pro detekci režimù predikce sousedních blokù)
// Tato metoda totiž potøebuje znát režimy sousedù (horizontální/vertikální), aby urèila, zda vložení dat zpùsobí šíøení chyby

///  Funkce vrací ukazatel na CU, kde soused leží
const TComDataCU* xGetPURight(UInt& uiRPartUnitIdx, const TComDataCU* pcCU, UInt uiCurrPartUnitIdx, Bool bEnforceSliceRestriction = true)
{

    // Pøíprava indexù a rozmìrù
    UInt uiAbsPartIdx = g_auiZscanToRaster[uiCurrPartUnitIdx];
    UInt uiAbsZorderCUIdx = g_auiZscanToRaster[pcCU->getZorderIdxInCtu()];

    const UInt numPartInCtuWidth = pcCU->getPic()->getNumPartInCtuWidth();
    const UInt frameWidthInCtus = pcCU->getPic()->getFrameWidthInCtus();
    const UInt cuWidthInParts = pcCU->getWidth(0) / pcCU->getPic()->getMinCUWidth();

    // Bìžný pøípad: pravý soused je stále uvnitø stejného CTU
    //    Nejprve se spoète sousední index, pak se rozhodne:
    //    - buï je soused uvnitø stejného CU,
    //    - nebo je na hranì CU (ale stále v témže CTU)
    if (RasterAddress::lessThanCol(uiAbsPartIdx, numPartInCtuWidth - 1, numPartInCtuWidth))
    {
        uiRPartUnitIdx = g_auiRasterToZscan[uiAbsPartIdx + 1];
        if (RasterAddress::isEqualCol(uiAbsPartIdx, uiAbsZorderCUIdx + cuWidthInParts - 1, numPartInCtuWidth))
        {
            return pcCU->getPic()->getCtu(pcCU->getCtuRsAddr());
        }
        uiRPartUnitIdx -= pcCU->getZorderIdxInCtu();
        return pcCU;
    }

    // Okraj snímku: pokud je aktuální CTU v posledním sloupci, pravý soused neexistuje
    if ((pcCU->getCtuRsAddr() % frameWidthInCtus) >= (frameWidthInCtus - 1))
    {
        return NULL;
    }

    // Pøechod do pravého sousedního CTU:
    // (vypoète se odpovídající index v novém CTU, volitelnì se ovìøí omezení na stejný slice)
    const TComDataCU* pcCtuRight = pcCU->getPic()->getCtu(pcCU->getCtuRsAddr() + 1);
    uiRPartUnitIdx = g_auiRasterToZscan[uiAbsPartIdx - numPartInCtuWidth + 1];

    if (bEnforceSliceRestriction && !pcCU->CUIsFromSameSlice(pcCtuRight))
    {
        return NULL;
    }
    return pcCtuRight;
}

/// Najde PU pod aktuálnm blokem (analogicky jako v xGetPURight)
const TComDataCU* xGetPUBelow(UInt& uiBPartUnitIdx, const TComDataCU* pcCU, UInt uiCurrPartUnitIdx, Bool bEnforceSliceRestriction = true)
{
    // Pøíprava indexù a rozmìrù
    UInt uiAbsPartIdx = g_auiZscanToRaster[uiCurrPartUnitIdx];
    UInt uiAbsZorderCUIdx = g_auiZscanToRaster[pcCU->getZorderIdxInCtu()];

    const UInt numPartInCtuWidth = pcCU->getPic()->getNumPartInCtuWidth();
    const UInt numPartInCtuHeight = pcCU->getPic()->getNumPartInCtuHeight();
    const UInt frameWidthInCtus = pcCU->getPic()->getFrameWidthInCtus();
    const UInt frameHeightInCtus = pcCU->getPic()->getFrameHeightInCtus();
    const UInt cuHeightInParts = pcCU->getHeight(0) / pcCU->getPic()->getMinCUHeight();

    // Bìžný pøípad: soused dole je stále v rámci stejného CTU
    // Podobnì jako u pravého souseda se øeší i hrana aktuálního CU
    if (RasterAddress::lessThanRow(uiAbsPartIdx, numPartInCtuHeight - 1, numPartInCtuWidth))
    {
        uiBPartUnitIdx = g_auiRasterToZscan[uiAbsPartIdx + numPartInCtuWidth];
        if (RasterAddress::isEqualRow(uiAbsPartIdx, uiAbsZorderCUIdx + (cuHeightInParts - 1) * numPartInCtuWidth, numPartInCtuWidth))
        {
            return pcCU->getPic()->getCtu(pcCU->getCtuRsAddr());
        }
        uiBPartUnitIdx -= pcCU->getZorderIdxInCtu();
        return pcCU;
    }

    // Okraj snímku: pokud je CTU v posledním øádku, soused dole neexistuje
    if ((pcCU->getCtuRsAddr() / frameWidthInCtus) >= (frameHeightInCtus - 1))
    {
        return NULL;
    }

    // Pøechod do dolního CTU: spoèítá se odpovídající index a zkontroluje slice
    const TComDataCU* pcCtuBelow = pcCU->getPic()->getCtu(pcCU->getCtuRsAddr() + frameWidthInCtus);
    uiBPartUnitIdx = g_auiRasterToZscan[uiAbsPartIdx - pcCU->getPic()->getNumPartitionsInCtu() + numPartInCtuWidth];

    if (bEnforceSliceRestriction && !pcCU->CUIsFromSameSlice(pcCtuBelow))
    {
        return NULL;
    }

    return pcCtuBelow;
}


// Tøída

// Konstruktor inicializuje výchozí stav metody 1A
Method1DCT_DST::Method1DCT_DST()
    : m_payloadIdx(0)
    , m_isHeaderRead(false)
    , m_extractionComplete(false)
    , m_payloadSizeBytes(0)
    , m_payloadBitsExtracted(0)
{
}

Method1DCT_DST::~Method1DCT_DST()
{
}

// Identifikátor metody
Int Method1DCT_DST::getMethodId() const
{
    return DATA_HIDING_METHOD_1DCT_DST;
}

// Konfigurace
Void Method1DCT_DST::configure(const std::string& payloadFile, const std::string& outputFile)
{
    // uložení výstupní cesty a nulování stavu
    m_outputFile = outputFile;
    m_payloadIdx = 0;
    m_payloadBits.clear();
    m_extractedBits.clear();
    m_isHeaderRead = false;
    m_extractionComplete = false;
    m_payloadSizeBytes = 0;
    m_payloadBitsExtracted = 0;
    m_headerBits.clear();

    if (!payloadFile.empty())
    {
        xLoadPayloadFile(payloadFile);
    }
}

///  Naète payload soubor a pøevede jej do bitového vektoru
Void Method1DCT_DST::xLoadPayloadFile(const std::string& payloadFile)
{
    // otevøení souboru 
    FILE* fp = fopen(payloadFile.c_str(), "rb");
    if (fp == NULL)
    {
        fprintf(stderr, "\nUnable to open payload file '%s' for reading.\n", payloadFile.c_str());
        exit(EXIT_FAILURE);
    }

    // sekvenèní naètení 
    std::vector<UChar> payloadBytes;
    Int byteVal = 0;
    while ((byteVal = fgetc(fp)) != EOF)
    {
        payloadBytes.push_back((UChar)byteVal);
    }
    fclose(fp);

    // pokud není co vkládat
    if (payloadBytes.empty())
    {
        fprintf(stderr, "\nPayload file '%s' is empty.\n", payloadFile.c_str());
        exit(EXIT_FAILURE);
    }

    // pøíprava bufferu
    const UInt payloadSizeBytes = (UInt)payloadBytes.size();
    m_payloadBits.clear();
    m_payloadBits.reserve(PAYLOAD_SIZE_HEADER_BITS + payloadSizeBytes * 8);

    // zápis hlavièky
    for (Int bitPos = 31; bitPos >= 0; bitPos--)
    {
        m_payloadBits.push_back((payloadSizeBytes >> bitPos) & 1);
    }

    // pøevod každého bajtu na 8 bitù a pøidání za hlavièku
    for (UInt i = 0; i < payloadSizeBytes; i++)
    {
        const UChar b = payloadBytes[i];
        for (Int bitPos = 7; bitPos >= 0; bitPos--)
        {
            m_payloadBits.push_back((b >> bitPos) & 1);
        }
    }
}

/// Finále extrakce: ovìøí konzistenci, pøevede extrahované bity na bajty a zapíše je do výstupního souboru
Void Method1DCT_DST::flushExtractedData()
{
    if (m_outputFile.empty())
    {
        return;
    }

    // pokud nebyla kompletnì naètena 32bit hlavièka délky, nelze bezpeènì urèit velikost zprávy
    if (!m_isHeaderRead)
    {
        fprintf(stderr, "\nWarning: payload size header incomplete (%u/%u bits extracted).\n",
            (UInt)m_headerBits.size(), PAYLOAD_SIZE_HEADER_BITS);
        return;
    }

    // pokud bylo extrahováno ménì bitù než udává hlavièka
    if (m_payloadBitsExtracted < m_payloadSizeBytes * 8)
    {
        fprintf(stderr, "\nWarning: truncated payload (%u/%u bits extracted).\n",
            m_payloadBitsExtracted, m_payloadSizeBytes * 8);
    }

    // není  k dispozici žádný payload bit -> není co zapisovat
    if (m_extractedBits.empty())
    {
        return;
    }

    // otevøení souboru a zápis
    FILE* fp = fopen(m_outputFile.c_str(), "wb");
    if (fp == NULL)
    {
        fprintf(stderr, "\nUnable to open output file '%s' for writing extracted payload.\n", m_outputFile.c_str());
        exit(EXIT_FAILURE);
    }

    const UInt numBytesToWrite = std::min(m_payloadSizeBytes, m_payloadBitsExtracted / 8);
    UInt       byteVal = 0;
    UInt       bitPos = 0;
    UInt       bytesWritten = 0;
    for (UInt i = 0; i < m_extractedBits.size() && bytesWritten < numBytesToWrite; i++)
    {
        byteVal = (byteVal << 1) | (m_extractedBits[i] & 1);
        bitPos++;
        if (bitPos == 8)
        {
            fputc(byteVal, fp);
            byteVal = 0;
            bitPos = 0;
            bytesWritten++;
        }
    }
    fclose(fp);
}

/// Vrátí další  bit pro vkládání a posune index
Bool Method1DCT_DST::xNextPayloadBit(Int& bit)
{
    if (m_payloadIdx >= m_payloadBits.size())
    {
        return false;
    }
    bit = m_payloadBits[m_payloadIdx++];
    return true;
}

/// Test: intra mód pravého souseda patøí do množiny indikující horizontální riziko propagace chyby
Bool Method1DCT_DST::xIsModeInHorizontalRightSet(Int mode)
{
    return (mode == PLANAR_IDX) || (mode >= DC_IDX && mode <= 25);
}

///  Test: mód horního-pravého souseda pro horizontální komponentu propagace
Bool Method1DCT_DST::xIsModeInHorizontalUpperRightSet(Int mode)
{
    return (mode == PLANAR_IDX) || (mode >= 2 && mode <= HOR_IDX);
}

///  Test: mód spodního souseda indikuje vertikální riziko propagace
Bool Method1DCT_DST::xIsModeInVerticalLowerSet(Int mode)
{
    return (mode == PLANAR_IDX) || (mode == DC_IDX) || (mode >= 11 && mode <= VER_IDX + 8);
}

///  Test:  mód dolního-levého souseda pro vertikální komponentu propagace
Bool Method1DCT_DST::xIsModeInVerticalLowerLeftSet(Int mode)
{
    return (mode == PLANAR_IDX) || (mode >= VER_IDX && mode <= VER_IDX + 8);
}

///  Test: mód pravého-dolního souseda indikuje diagonální riziko propagace
Bool Method1DCT_DST::xIsModeInDiagonalLowerRightSet(Int mode)
{
    return (mode == PLANAR_IDX) || (mode == DC_IDX) || (mode >= 11 && mode <= 25);
}


/// Získá luma intra mód sousedního bloku podle relativního posunu (dx,dy)
/// (1,0)=pravý, (0,1)=dolní, (1,1)=pravý-dolní
Bool Method1DCT_DST::xGetNeighbourLumaIntraMode(const TComDataCU* pcCU, UInt uiRefPartUnitIdx, Int deltaRasterX, Int deltaRasterY, Int& outMode)
{
    UInt uiNeibPartUnitIdx = MAX_UINT;
    const TComDataCU* pcNeibCU = NULL;

    // výbìr souseda podle požadovaného smìru (pravý, dolní, pravý-dolní)
    if (deltaRasterX == 1 && deltaRasterY == 0)
    {
        pcNeibCU = xGetPURight(uiNeibPartUnitIdx, pcCU, uiRefPartUnitIdx);
    }
    else if (deltaRasterX == 0 && deltaRasterY == 1)
    {
        pcNeibCU = xGetPUBelow(uiNeibPartUnitIdx, pcCU, uiRefPartUnitIdx);
    }
    else if (deltaRasterX == 1 && deltaRasterY == 1)
    {
        UInt uiBelowIdx = MAX_UINT;
        const TComDataCU* pcBelowCU = xGetPUBelow(uiBelowIdx, pcCU, uiRefPartUnitIdx);
        if (pcBelowCU == NULL || uiBelowIdx == MAX_UINT)
        {
            return false;
        }
        pcNeibCU = xGetPURight(uiNeibPartUnitIdx, pcBelowCU, uiBelowIdx);
    }
    else
    {
        // nepodporovaný smìr
        return false;
    }

    // kontrola, že soused byl úspìšnì nalezen
    if (pcNeibCU == NULL || uiNeibPartUnitIdx == MAX_UINT)
    {
        return false;
    }

    // klasifikace pracuje s intra módy, proto inter soused ignorujeme
    if (!pcNeibCU->isIntra(uiNeibPartUnitIdx))
    {
        return false;
    }

    // vrácení luma intra módu souseda 
    outMode = pcNeibCU->getIntraDir(CHANNEL_TYPE_LUMA, uiNeibPartUnitIdx);
    return true;
}

/// Testuje dva sousedy: pravý a horní-pravý. Pokud alespoò jeden splní pøíslušnou množinu módù, vrací true
Bool Method1DCT_DST::xEvalHorizontalPropagation(const TComDataCU* pcCU, UInt uiPartRT, UInt /*uiPartLT*/, UInt /*uiPartLB*/)
{
    Int mode = 0;

    // 1. test: pravý soused
    UInt uiNeibPartIdx = MAX_UINT;
    const TComDataCU* pcNeibCU = xGetPURight(uiNeibPartIdx, pcCU, uiPartRT);
    if (pcNeibCU != NULL && uiNeibPartIdx != MAX_UINT && pcNeibCU->isIntra(uiNeibPartIdx))
    {
        mode = pcNeibCU->getIntraDir(CHANNEL_TYPE_LUMA, uiNeibPartIdx);
        if (xIsModeInHorizontalRightSet(mode))
        {
            return true;
        }
    }

    // 2. test: horní-pravý soused
    pcNeibCU = pcCU->getPUAboveRight(uiNeibPartIdx, uiPartRT, 1);
    if (pcNeibCU != NULL && uiNeibPartIdx != MAX_UINT && pcNeibCU->isIntra(uiNeibPartIdx))
    {
        mode = pcNeibCU->getIntraDir(CHANNEL_TYPE_LUMA, uiNeibPartIdx);
        if (xIsModeInHorizontalUpperRightSet(mode))
        {
            return true;
        }
    }

    // žádný z horizontálních testù nevyšel
    return false;
}

/// Testuje dva sousedy: dolní a dolní-levý. Pokud alespoò jeden splní pøíslušnou množinu módù, vrací true
Bool Method1DCT_DST::xEvalVerticalPropagation(const TComDataCU* pcCU, UInt uiPartLB)
{
    Int mode = 0;

    // 1. test: dolní soused
    UInt uiNeibPartIdx = MAX_UINT;
    const TComDataCU* pcNeibCU = xGetPUBelow(uiNeibPartIdx, pcCU, uiPartLB);
    if (pcNeibCU != NULL && uiNeibPartIdx != MAX_UINT && pcNeibCU->isIntra(uiNeibPartIdx))
    {
        mode = pcNeibCU->getIntraDir(CHANNEL_TYPE_LUMA, uiNeibPartIdx);
        if (xIsModeInVerticalLowerSet(mode))
        {
            return true;
        }
    }

    // 2. test: dolní-levý soused
    pcNeibCU = pcCU->getPUBelowLeft(uiNeibPartIdx, uiPartLB, 1);
    if (pcNeibCU != NULL && uiNeibPartIdx != MAX_UINT && pcNeibCU->isIntra(uiNeibPartIdx))
    {
        mode = pcNeibCU->getIntraDir(CHANNEL_TYPE_LUMA, uiNeibPartIdx);
        if (xIsModeInVerticalLowerLeftSet(mode))
        {
            return true;
        }
    }

    // žádný z vertikálních testù nevyšel
    return false;
}

/// Pokud soused není dostupný/intra, vrací false. Jinak ovìøí pøíslušnost módu do diagonální množiny
Bool Method1DCT_DST::xEvalDiagonalPropagation(const TComDataCU* pcCU, UInt uiPartRB)
{
    // naètení módu pravého-dolního souseda
    Int mode = 0;
    if (!xGetNeighbourLumaIntraMode(pcCU, uiPartRB, 1, 1, mode))
    {
        return false;
    }

    // rozhodnutí podle množiny módù
    return xIsModeInDiagonalLowerRightSet(mode);
}

///  Klasifikuje aktuální luma intra PU do Case 1..5 dle metody z èlánku
/// Pokud blok nesplòuje podmínky použití metody, vrací METHOD1_CASE_INVALID
Int Method1DCT_DST::classifyBlockCase(TComDataCU* pcCU, UInt uiAbsPartIdx, UInt uiDepth)
{
    // vstupní validace: metoda je definována pouze pro validní intra bloky ve správné hloubce
    if (pcCU == NULL)
    {
        return METHOD1_CASE_INVALID;
    }

    if (!pcCU->getSlice()->isIntra())
    {
        return METHOD1_CASE_INVALID;
    }

    if (!pcCU->isIntra(uiAbsPartIdx))
    {
        return METHOD1_CASE_INVALID;
    }

    if (pcCU->getDepth(uiAbsPartIdx) != uiDepth)
    {
        return METHOD1_CASE_INVALID;
    }

    if (pcCU->getPartitionSize(uiAbsPartIdx) == NUMBER_OF_PART_SIZES)
    {
        return METHOD1_CASE_INVALID;
    }

    // odvození referenèních rohù aktuální PU:
    // LT (left-top), RT (right-top), LB (left-bottom)
    // tyto body slouží k navázání na sousední PU pøi hodnocení propagace
    UInt uiPartLT = 0;
    UInt uiPartRT = 0;
    UInt uiPartLB = 0;
    pcCU->deriveLeftRightTopIdxGeneral(uiAbsPartIdx, 0, uiPartLT, uiPartRT);
    pcCU->deriveLeftBottomIdxGeneral(uiAbsPartIdx, 0, uiPartLB);

    // pøevod do raster a dopoèet RB (right-bottom) rohu PU
    // RB je potøeba pro diagonální test propagace
    const UInt uiRasterLT = g_auiZscanToRaster[uiPartLT];
    const UInt uiRasterRT = g_auiZscanToRaster[uiPartRT];
    const UInt uiRasterLB = g_auiZscanToRaster[uiPartLB];
    const UInt uiPartRB = g_auiRasterToZscan[uiRasterRT + (uiRasterLB - uiRasterLT)];

    // vyhodnocení tøí typù rizika propagace chyby
    const Bool bHorizontal = xEvalHorizontalPropagation(pcCU, uiPartRT, uiPartLT, uiPartLB);
    const Bool bVertical = xEvalVerticalPropagation(pcCU, uiPartLB);
    const Bool bDiagonal = xEvalDiagonalPropagation(pcCU, uiPartRB);

    // mapování kombinací pøíznakù na case dle pravidel metody  (tabulka 2 v èlánku)
    if (bHorizontal && !bVertical)
    {
        return METHOD1_CASE_1;
    }
    if (!bHorizontal && bVertical)
    {
        return METHOD1_CASE_2;
    }
    if (!bHorizontal && !bVertical && bDiagonal)
    {
        return METHOD1_CASE_3;
    }
    if (!bHorizontal && !bVertical && !bDiagonal)
    {
        return METHOD1_CASE_4;
    }
    if (bHorizontal && bVertical)
    {
        return METHOD1_CASE_5;
    }

    return METHOD1_CASE_INVALID;
}

// --- pomocné fce ---

///Vypoèítá t  pro koeficient tak, aby jeho parita odpovídala vkládanému bitu h
Int Method1DCT_DST::xCalcParityT(TCoeff lead, Int h)
{

    // nulový lead koeficient se neupravuje (není vhodný pro embedding)
    if (lead == 0)
    {
        return 0;
    }

    // urèení parity a kontrola, zda už parita odpovídá požadovanému bitu h
    const Bool isOdd = (abs(lead) & 1) != 0;
    const Bool match = (h == 1 && isOdd) || (h == 0 && !isOdd);
    if (match)
    {
        return 0;
    }

    // pokud parita nesedí, zmìní se koeficient o +-1 podle znaménka
    return (lead > 0) ? 1 : -1;
}

/// Pomocná indexace 2D pozice (row,col) na lineární index v TU
UInt Method1DCT_DST::xCoeffIdx(UInt width, UInt row, UInt col)
{
    return row * width + col;
}

/// Jestli je použitelný - pro embedding/extrakci se používají pouze nenulové lead koeficienty
Bool Method1DCT_DST::xIsLeadSlotEligible(TCoeff lead)
{
    return lead != 0;
}

/// Rozšíøené ovìøení: Ovìøuje, že pøípadná korekce parity nepovede na nežádoucí nulovou hodnotu
Bool Method1DCT_DST::xIsLeadSlotEligible(TCoeff lead, Int h)
{
    if (lead == 0)
    {
        return false;
    }
    const Int t = xCalcParityT(lead, h);
    return (t == 0 || lead + t != 0);
}

/// Vloží bit h do jednoho koeficientu
Void Method1DCT_DST::xEmbedSingle(TCoeff* piQCoef, UInt idx, Int h)
{
    if (piQCoef[idx] == 0)
    {
        return;
    }
    const Int t = xCalcParityT(piQCoef[idx], h);
    piQCoef[idx] += t;
}

/// Vloží bit h do dvojice koeficientù - lead koeficient nese paritu, druhý koeficient kompenzuje zmìnu
Void Method1DCT_DST::xEmbedPair(TCoeff* piQCoef, UInt width, UInt r0, UInt c0, UInt r1, UInt c1, Int h)
{
    // výpoèet indexu lead pozice a kontrola nenulové hodnoty
    const UInt i0 = xCoeffIdx(width, r0, c0);
    if (piQCoef[i0] == 0)
    {
        return;
    }

    // pokud parita už souhlasí (t==0), není potøeba žádná zmìna
    const Int t = xCalcParityT(piQCoef[i0], h);
    if (t == 0)
    {
        return;
    }

    piQCoef[i0] += t;
    piQCoef[xCoeffIdx(width, r1, c1)] -= t;
}

/// Lead koeficient nese paritu bitu h, další dva koeficienty kompenzují zmìnu tak, aby byl dopad na blok øízený
Void Method1DCT_DST::xEmbedTriple(TCoeff* piQCoef, UInt width, UInt r0, UInt c0, UInt r1, UInt c1, UInt r2, UInt c2, Int h)
{
    // Výpoèet indexu lead pozice a kontrola, že lead koeficient je nenulový
    const UInt i0 = xCoeffIdx(width, r0, c0);
    if (piQCoef[i0] == 0)
    {
        return;
    }

    // Paritní korekce t: pokud už parita odpovídá bitu h (t==0), nic se nemìní
    const Int t = xCalcParityT(piQCoef[i0], h);
    if (t == 0)
    {
        return;
    }

    // Aplikace triple vzoru: lead +t, pomocný1 -t, pomocný2 +t
    // Cílem je vložit bit pøi kontrolované redistribuci zmìny mezi koeficienty
    piQCoef[i0] += t;
    piQCoef[xCoeffIdx(width, r1, c1)] -= t;
    piQCoef[xCoeffIdx(width, r2, c2)] += t;
}

/// Podle blockCase a velikosti TU (4x4/8x8) vybírá lead pozice a vhodný embedding vzor
/// (single/pair/triple/special case5), do kterých postupnì zapisuje bity
Void Method1DCT_DST::embedData(DataHidingEmbedContext& ctx)
{
    // naètení dat specifických pro metodu 
    const Method1EmbedData* m1 = static_cast<const Method1EmbedData*>(ctx.methodData);
    const Int blockCase = m1 ? m1->blockCase : 0;

    // podmínky:
    // - musí existovat pole koeficientù
    // - blockCase musí být validní
    // - payload nesmí být vyèerpán
    if (ctx.quantCoeffs == NULL || blockCase <= 0 || m_payloadIdx >= m_payloadBits.size())
    {
        return;
    }

    TCoeff* const piQCoef = ctx.quantCoeffs;
    const UInt    w = ctx.tuWidth;
    const UInt    h = ctx.tuHeight;


    // BLOK TU 4x4
    if (w == 4 && h == 4)
    {
        if (blockCase == METHOD1_CASE_1)
        {
            for (UInt i = 0; i < 4; i++)
            {
                const UInt   idx = xCoeffIdx(w, i, 0);
                const TCoeff lead = piQCoef[idx];

                // payload došel -> vkládání konèí
                if (m_payloadIdx >= m_payloadBits.size())
                {
                    return;
                }

                const Int bit = m_payloadBits[m_payloadIdx];

                // Slot není vhodný pro daný bit -> pøeskoèit bez inkrementace payload indexu
                if (!xIsLeadSlotEligible(lead, bit))
                {
                    continue;
                }

                // bit je pøijat pro vkládání
                m_payloadIdx++;
                
                xEmbedTriple(piQCoef, w, i, 0, i, 2, i, 3, bit);
            }
        }
        // Case 2/3
        else if (blockCase == METHOD1_CASE_2 || blockCase == METHOD1_CASE_3)
        {
            for (UInt j = 0; j < 4; j++)
            {
                const UInt   idx = xCoeffIdx(w, 0, j);
                const TCoeff lead = piQCoef[idx];
                if (m_payloadIdx >= m_payloadBits.size())
                {
                    return;
                }
                const Int bit = m_payloadBits[m_payloadIdx];
                if (!xIsLeadSlotEligible(lead, bit))
                {
                    continue;
                }
                m_payloadIdx++;
                xEmbedTriple(piQCoef, w, 0, j, 2, j, 3, j, bit);
            }
        }

        // Case 4
        else if (blockCase == METHOD1_CASE_4)
        {
            for (UInt i = 0; i < 16; i++)
            {
                const TCoeff lead = piQCoef[i];
                if (m_payloadIdx >= m_payloadBits.size())
                {
                    return;
                }
                const Int bit = m_payloadBits[m_payloadIdx];
                if (!xIsLeadSlotEligible(lead, bit))
                {
                    continue;
                }
                m_payloadIdx++;
                xEmbedSingle(piQCoef, i, bit);
            }
        }

        // Case 5
        else if (blockCase == METHOD1_CASE_5)
        {
            const UInt   i00 = xCoeffIdx(w, 0, 0);
            const TCoeff lead = piQCoef[i00];
            if (m_payloadIdx >= m_payloadBits.size())
            {
                return;
            }
            const Int bit = m_payloadBits[m_payloadIdx];
            if (xIsLeadSlotEligible(lead, bit))
            {
                m_payloadIdx++;
                const Int t = xCalcParityT(lead, bit);
                if (t != 0)
                {
                    piQCoef[i00] += t;
                    piQCoef[xCoeffIdx(w, 0, 2)] -= t;
                    piQCoef[xCoeffIdx(w, 0, 3)] += t;
                    piQCoef[xCoeffIdx(w, 2, 0)] -= t;
                    piQCoef[xCoeffIdx(w, 2, 2)] += t;
                    piQCoef[xCoeffIdx(w, 2, 3)] -= t;
                    piQCoef[xCoeffIdx(w, 3, 0)] += t;
                    piQCoef[xCoeffIdx(w, 3, 2)] -= t;
                    piQCoef[xCoeffIdx(w, 3, 3)] += t;
                }
            }
        }
    }

    // BLOK TU 8x8
    else if (w == 8 && h == 8)
    {
        if (blockCase == METHOD1_CASE_1)
        {
            for (UInt i = 0; i < 8; i++)
            {
                const UInt   idx = xCoeffIdx(w, i, 0);
                const TCoeff lead = piQCoef[idx];
                if (m_payloadIdx >= m_payloadBits.size())
                {
                    return;
                }
                const Int bit = m_payloadBits[m_payloadIdx];
                if (!xIsLeadSlotEligible(lead, bit))
                {
                    continue;
                }
                m_payloadIdx++;
                xEmbedPair(piQCoef, w, i, 0, i, 4, bit);
            }
        }

        // Case 2/3 
        else if (blockCase == METHOD1_CASE_2 || blockCase == METHOD1_CASE_3)
        {
            for (UInt j = 0; j < 8; j++)
            {
                const UInt   idx = xCoeffIdx(w, 0, j);
                const TCoeff lead = piQCoef[idx];
                if (m_payloadIdx >= m_payloadBits.size())
                {
                    return;
                }
                const Int bit = m_payloadBits[m_payloadIdx];
                if (!xIsLeadSlotEligible(lead, bit))
                {
                    continue;
                }
                m_payloadIdx++;
                xEmbedPair(piQCoef, w, 0, j, 4, j, bit);
            }
        }

        // Case 4
        else if (blockCase == METHOD1_CASE_4)
        {
            for (UInt i = 0; i < 64; i++)
            {
                const TCoeff lead = piQCoef[i];
                if (m_payloadIdx >= m_payloadBits.size())
                {
                    return;
                }
                const Int bit = m_payloadBits[m_payloadIdx];
                if (!xIsLeadSlotEligible(lead, bit))
                {
                    continue;
                }
                m_payloadIdx++;
                xEmbedSingle(piQCoef, i, bit);
            }
        }

        // Case 5 
        else if (blockCase == METHOD1_CASE_5)
        {
            const UInt   i00 = xCoeffIdx(w, 0, 0);
            const TCoeff lead = piQCoef[i00];
            if (m_payloadIdx >= m_payloadBits.size())
            {
                return;
            }
            const Int bit = m_payloadBits[m_payloadIdx];
            if (xIsLeadSlotEligible(lead, bit))
            {
                m_payloadIdx++;
                const Int t = xCalcParityT(lead, bit);
                if (t != 0)
                {
                    piQCoef[i00] += t;
                    piQCoef[xCoeffIdx(w, 0, 4)] -= t;
                    piQCoef[xCoeffIdx(w, 4, 0)] -= t;
                    piQCoef[xCoeffIdx(w, 4, 4)] += t;
                }
            }
        }
    }
}

/// Rekurzivnì prochází TU strom v rámci aktuální CU a aplikuje Method 1A
Void Method1DCT_DST::xProcessTURecurse(TComTU& rTu, Int blockCase, Bool isEncoder)
{
    // naètení základních TU/CU parametrù potøebných pro rozhodnutí o rekurzi a zpracování
    TComDataCU* pcCU = rTu.getCU();
    const UInt  uiAbsPartIdx = rTu.GetAbsPartIdxTU();
    const UInt  uiTrIdx = rTu.GetTransformDepthRel();
    const UInt  uiDepth = rTu.GetTransformDepthTotal();
    const UInt  uiLog2TrSize = rTu.GetLog2LumaTrSize();

    // zda je aktuální TU dále dìlená dle HM transform stromu
    const UInt uiSubdiv = pcCU->getTransformIdx(uiAbsPartIdx) > uiTrIdx;

    Method1EmbedData m1data;
    m1data.blockCase = blockCase;

    // pokud je TU nad maximální povolenou velikostí dle SPS, je nutné pokraèovat do potomkù
    if (uiLog2TrSize > pcCU->getSlice()->getSPS()->getQuadtreeTULog2MaxSize())
    {
        TComTURecurse tuChild(rTu, true);
        do
        {
            xProcessTURecurse(tuChild, blockCase, isEncoder);
        } while (tuChild.nextSection(rTu));
        return;
    }

    // HM rekurze: pokud je TU dìlená a souèasnì nad minimální TU velikostí, pokraèujeme do child TU namísto zpracování aktuálního uzlu
    if (uiSubdiv && uiLog2TrSize > pcCU->getQuadtreeTULog2MinSizeInCU(uiAbsPartIdx))
    {
        TComTURecurse tuChild(rTu, true);
        do
        {
            xProcessTURecurse(tuChild, blockCase, isEncoder);
        } while (tuChild.nextSection(rTu));
        return;
    }

    // pokud luma CBF=0, v TU nejsou nenulové, tedy není kde bezpeènì vkládat/extrahovat bit
    if (pcCU->getCbf(uiAbsPartIdx, COMPONENT_Y, uiTrIdx) == 0)
    {
        return;
    }

    // ostatní velikosti se pøeskoèí (tato verze implementace je jen pro luma TU velikdosti 8x8 a 4x4)
    const UInt tuW = rTu.getRect(COMPONENT_Y).width;
    const UInt tuH = rTu.getRect(COMPONENT_Y).height;
    if ((tuW != 4 || tuH != 4) && (tuW != 8 || tuH != 8))
    {
        return;
    }

    // získání ukazatele na kvantované luma koeficienty aktuální TU
    TCoeff* piQCoef = pcCU->getCoeff(COMPONENT_Y) + rTu.getCoefficientOffset(COMPONENT_Y);

    // Encoder:
    // - naplní se DataHidingEmbedContext
    // - pøedá se obecný kontext + blockCase
    // - spustí se embedData()
    if (isEncoder)
    {
        DataHidingEmbedContext ctx;
        ctx.cu = pcCU;
        ctx.tu = &rTu;
        ctx.compID = COMPONENT_Y;
        ctx.quantCoeffs = piQCoef;
        ctx.numCoeff = tuW * tuH;
        ctx.tuWidth = tuW;
        ctx.tuHeight = tuH;
        ctx.useDST = rTu.useDST(COMPONENT_Y);
        ctx.qp = pcCU->getQP(uiAbsPartIdx);
        ctx.methodData = &m1data;
        embedData(ctx);
    }

    // Decoder:
    // - naplní se DataHidingExtractContext
    // - provede se extractData()
    // - pro 4x4 TU se volitelnì zavolá improveQuality() (post-korekce kvality)
    else
    {
        DataHidingExtractContext ctx;
        ctx.cu = pcCU;
        ctx.tu = &rTu;
        ctx.compID = COMPONENT_Y;
        ctx.quantCoeffs = piQCoef;
        ctx.numCoeff = tuW * tuH;
        ctx.tuWidth = tuW;
        ctx.tuHeight = tuH;
        ctx.useDST = rTu.useDST(COMPONENT_Y);
        ctx.qp = pcCU->getQP(uiAbsPartIdx);
        ctx.methodData = &m1data;
        extractData(ctx);
        if (tuW == 4 && tuH == 4)
        {
            improveQuality(ctx);
        }
    }
}

/// Zpracuje leaf CU: ovìøí vhodnost bloku, urèí blockCase a spustí TU-level rekurzi
Void Method1DCT_DST::xProcessLeafCU(TComDataCU* pcCU, UInt uiAbsPartIdx, UInt uiDepth, Bool isEncoder)
{
    // metoda je definována pro intra bloky; inter bloky se ignorují
    if (!pcCU->isIntra(uiAbsPartIdx))
    {
        return;
    }

    if (pcCU->getIPCMFlag(uiAbsPartIdx) || pcCU->getCUTransquantBypass(uiAbsPartIdx))
    {
        return;
    }

    // klasifikace bloku
    const Int blockCase = classifyBlockCase(pcCU, uiAbsPartIdx, uiDepth);
    if (blockCase <= 0)
    {
        return;
    }

    // po validaci se spustí TU prùchod pro aktuální CU s pøedaným blockCase
    TComTURecurse tuRecurse(pcCU, uiAbsPartIdx, uiDepth);
    xProcessTURecurse(tuRecurse, blockCase, isEncoder);
}


/// Rekurzivnì prochází CU strom v rámci CTU 
Void Method1DCT_DST::xProcessCtu(TComDataCU* pcCU, UInt uiAbsPartIdx, UInt uiDepth, Bool isEncoder)
{
    // v decoder režimu lze po dokonèení extrakce pøedèasnì ukonèit
    if (!isEncoder && m_extractionComplete)
    {
        return;
    }

    // rozhodnutí, zda pokraèovat níž v CU quadtree:
    // pokud aktuální uzel ještì není list dle depth/sps limitu, rekurzivnì dìlíme na 4 èásti
    const TComSPS& sps = *(pcCU->getSlice()->getSPS());
    if (uiDepth < pcCU->getDepth(uiAbsPartIdx) && uiDepth < sps.getLog2DiffMaxMinCodingBlockSize())
    {
        const UInt uiQNumParts = (pcCU->getPic()->getNumPartitionsInCtu() >> (uiDepth << 1)) >> 2;
        for (UInt uiPart = 0; uiPart < 4; uiPart++)
        {
            xProcessCtu(pcCU, uiAbsPartIdx + uiPart * uiQNumParts, uiDepth + 1, isEncoder);
        }
    }
    else
    {
        // list
        xProcessLeafCU(pcCU, uiAbsPartIdx, uiDepth, isEncoder);
    }
}

/// Zpracuje všechny CTU intra snímku a spouští CU/TU rekurzi
Void Method1DCT_DST::processPicture(TComPic* pcPic, Bool isEncoder)
{
    // zpracovávají se pouze validní intra snímky.
    if (pcPic == NULL || !pcPic->getSlice(0)->isIntra())
    {
        return;
    }

    // pokud je pøi dekódování payload kompletnì extrahován, není nutné pokraèovat
    if (!isEncoder && m_extractionComplete)
    {
        return;
    }

    // iterace pøes všechny CTU snímku a spuštìní rekurzivního prùchodu
    const UInt numCtus = pcPic->getNumberOfCtusInFrame();
    for (UInt ctuRsAddr = 0; ctuRsAddr < numCtus; ctuRsAddr++)
    {
        TComDataCU* pcCU = pcPic->getCtu(ctuRsAddr);
        xProcessCtu(pcCU, 0, 0, isEncoder);
    }
}

/// Nejprve skládá 32bit hlavièku udávající velikost, následnì ète bity zprávy až do dosažení limitu
Void Method1DCT_DST::xExtractLeadBit(TCoeff* piQCoef, UInt idx)
{
    // pokud je hotovo nebo slot není vhodný, nic se neète
    if (m_extractionComplete || !xIsLeadSlotEligible(piQCoef[idx]))
    {
        return;
    }

    const Int bit = (abs(piQCoef[idx]) & 1) ? 1 : 0;

    // ètení 32bit hlavièky
    // po naètení celé hlavièky se pøepne režim do ètení dat
    if (!m_isHeaderRead)
    {
        m_headerBits.push_back(bit);
        if (m_headerBits.size() == PAYLOAD_SIZE_HEADER_BITS)
        {
            m_payloadSizeBytes = 0;
            for (UInt i = 0; i < PAYLOAD_SIZE_HEADER_BITS; i++)
            {
                m_payloadSizeBytes = (m_payloadSizeBytes << 1) | (UInt)m_headerBits[i];
            }
            m_isHeaderRead = true;
            m_headerBits.clear();
        }
        return;
    }

    // ètení payload bitù do délky z hlavièky
    const UInt payloadBitLimit = m_payloadSizeBytes * 8;
    if (m_payloadBitsExtracted >= payloadBitLimit)
    {
        m_extractionComplete = true;
        return;
    }

    // uložení extrahovaného bitu
    m_extractedBits.push_back(bit);
    m_payloadBitsExtracted++;
    if (m_payloadBitsExtracted >= payloadBitLimit)
    {
        m_extractionComplete = true;
    }
}

// extrakce zprávy
Void Method1DCT_DST::extractData(DataHidingExtractContext& ctx)
{
    // naètení dat pro metodu 
    const Method1EmbedData* m1 = static_cast<const Method1EmbedData*>(ctx.methodData);
    const Int blockCase = m1 ? m1->blockCase : 0;

    // musí existovat koeficienty, validní case, a extrakce nesmí být hotová
    if (ctx.quantCoeffs == NULL || blockCase <= 0 || m_extractionComplete)
    {
        return;
    }

    TCoeff* const piQCoef = ctx.quantCoeffs;
    const UInt    w = ctx.tuWidth;
    const UInt    h = ctx.tuHeight;

    // TU 4x4
    if (w == 4 && h == 4)
    {
        switch (blockCase)
        {
        // Case 1
        case METHOD1_CASE_1:
            for (UInt i = 0; i < 4; i++)
            {
                if (m_extractionComplete)
                {
                    return;
                }
                const UInt idx = xCoeffIdx(w, i, 0);
                if (!xIsLeadSlotEligible(piQCoef[idx]))
                {
                    continue;
                }
                 
                xExtractLeadBit(piQCoef, idx);
            }
            break;
        // Case 2/3
        case METHOD1_CASE_2:
        case METHOD1_CASE_3:
            for (UInt j = 0; j < 4; j++)
            {
                if (m_extractionComplete)
                {
                    return;
                }
                const UInt idx = xCoeffIdx(w, 0, j);
                if (!xIsLeadSlotEligible(piQCoef[idx]))
                {
                    continue;
                }
                xExtractLeadBit(piQCoef, idx);
            }
            break;
        // Case 4
        case METHOD1_CASE_4:
            for (UInt i = 0; i < 16; i++)
            {
                if (m_extractionComplete)
                {
                    return;
                }
                if (!xIsLeadSlotEligible(piQCoef[i]))
                {
                    continue;
                }
                xExtractLeadBit(piQCoef, i);
            }
            break;
        // Case 5
        case METHOD1_CASE_5:
        {
            const UInt idx = xCoeffIdx(w, 0, 0);
            if (!m_extractionComplete && xIsLeadSlotEligible(piQCoef[idx]))
            {
                xExtractLeadBit(piQCoef, idx);
            }
        }
        break;
        default:
            break;
        }
    }
    // TU 8x8
    else if (w == 8 && h == 8)
    {
        switch (blockCase)
        {
        case METHOD1_CASE_1:
            for (UInt i = 0; i < 8; i++)
            {
                if (m_extractionComplete)
                {
                    return;
                }
                const UInt idx = xCoeffIdx(w, i, 0);
                if (!xIsLeadSlotEligible(piQCoef[idx]))
                {
                    continue;
                }
                xExtractLeadBit(piQCoef, idx);
            }
            break;
        case METHOD1_CASE_2:
        case METHOD1_CASE_3:
            for (UInt j = 0; j < 8; j++)
            {
                if (m_extractionComplete)
                {
                    return;
                }
                const UInt idx = xCoeffIdx(w, 0, j);
                if (!xIsLeadSlotEligible(piQCoef[idx]))
                {
                    continue;
                }
                xExtractLeadBit(piQCoef, idx);
            }
            break;
        case METHOD1_CASE_4:
            for (UInt i = 0; i < 64; i++)
            {
                if (m_extractionComplete)
                {
                    return;
                }
                if (!xIsLeadSlotEligible(piQCoef[i]))
                {
                    continue;
                }
                xExtractLeadBit(piQCoef, i);
            }
            break;
        case METHOD1_CASE_5:
        {
            const UInt idx = xCoeffIdx(w, 0, 0);
            if (!m_extractionComplete && xIsLeadSlotEligible(piQCoef[idx]))
            {
                xExtractLeadBit(piQCoef, idx);
            }
        }
        break;
        default:
            break;
        }
    }
}
/// 1D inverzní DST 4x4 
Void xFastInverseDst4x4(const TCoeff* src, TCoeff* dst, Int shift, const TCoeff outputMinimum, const TCoeff outputMaximum)
{
    for (Int i = 0; i < 4; i++)
    {
        TCoeff c[4];
        c[0] = src[i];
        c[1] = src[4 + i];
        c[2] = src[8 + i];
        c[3] = src[12 + i];

        for (Int column = 0; column < 4; column++)
        {
            TCoeff result = 0;
            for (Int row = 0; row < 4; row++)
            {
                result += c[row] * g_as_DST_MAT_4[TRANSFORM_INVERSE][row][column];
            }
            dst[(i * 4) + column] = Clip3(outputMinimum, outputMaximum, rightShift((result + ((shift > 0) ? (1 << (shift - 1)) : 0)), shift));
        }
    }
}

/// Dekvantizace 4x4 luma koeficientù an transformaèní koeficienty
Void xDequant4x4(const TCoeff* piQCoef, TCoeff* piCoef, const TComDataCU* pcCU, const QpParam& cQP)
{
    // výbìr bitové hloubky
#if O0043_BEST_EFFORT_DECODING
    const Int channelBitDepth = pcCU->getSlice()->getSPS()->getStreamBitDepth(CHANNEL_TYPE_LUMA);
#else
    const Int channelBitDepth = pcCU->getSlice()->getSPS()->getBitDepth(CHANNEL_TYPE_LUMA);
#endif
    // výpoèet parametrù
    const Int maxLog2TrDynamicRange = pcCU->getSlice()->getSPS()->getMaxLog2TrDynamicRange(CHANNEL_TYPE_LUMA);
    const Int iTransformShift = getTransformShift(channelBitDepth, 2, maxLog2TrDynamicRange);
    const Int rightShift = IQUANT_SHIFT - (iTransformShift + cQP.per);
    const Int scale = g_invQuantScales[cQP.rem];
    const TCoeff transformMinimum = -(1 << maxLog2TrDynamicRange);
    const TCoeff transformMaximum = (1 << maxLog2TrDynamicRange) - 1;
    const UInt targetInputBitDepth = std::min<UInt>((maxLog2TrDynamicRange + 1), (((sizeof(Intermediate_Int) * 8) + rightShift) - (IQUANT_SHIFT + 1)));
    const Intermediate_Int inputMinimum = -(1 << (targetInputBitDepth - 1));
    const Intermediate_Int inputMaximum = (1 << (targetInputBitDepth - 1)) - 1;


    if (rightShift > 0)
    {
        const Intermediate_Int iAdd = 1 << (rightShift - 1);
        for (Int n = 0; n < 16; n++)
        {
            const TCoeff           clipQCoef = TCoeff(Clip3<Intermediate_Int>(inputMinimum, inputMaximum, piQCoef[n]));
            const Intermediate_Int iCoeffQ = (Intermediate_Int(clipQCoef) * scale + iAdd) >> rightShift;
            piCoef[n] = TCoeff(Clip3<Intermediate_Int>(transformMinimum, transformMaximum, iCoeffQ));
        }
    }
    else
    {
        const Int leftShift = -rightShift;
        for (Int n = 0; n < 16; n++)
        {
            const TCoeff           clipQCoef = TCoeff(Clip3<Intermediate_Int>(inputMinimum, inputMaximum, piQCoef[n]));
            const Intermediate_Int iCoeffQ = (Intermediate_Int(clipQCoef) * scale) << leftShift;
            piCoef[n] = TCoeff(Clip3<Intermediate_Int>(transformMinimum, transformMaximum, iCoeffQ));
        }
    }
}

/// Pøevod kvantovaných 4x4 koeficientù na residual v prostorové doménì
Void xInvDst4x4ToResidual(const TCoeff* piQCoef, Pel resi[4][4], const TComDataCU* pcCU, const QpParam& cQP)
{
    // výbìr bitové hloubky dle konfigurace
#if O0043_BEST_EFFORT_DECODING
    const Int channelBitDepth = pcCU->getSlice()->getSPS()->getStreamBitDepth(CHANNEL_TYPE_LUMA);
#else
    const Int channelBitDepth = pcCU->getSlice()->getSPS()->getBitDepth(CHANNEL_TYPE_LUMA);
#endif
    // Pøíprava  bufferù a parametrù pro dvì inverzní DST fáze
    const Int maxLog2TrDynamicRange = pcCU->getSlice()->getSPS()->getMaxLog2TrDynamicRange(CHANNEL_TYPE_LUMA);
    TCoeff dequant[16];
    TCoeff tmp[16];
    TCoeff block[16];

    // dekvantizace
    xDequant4x4(piQCoef, dequant, pcCU, cQP);

    const Int shift_1st = g_transformMatrixShift[TRANSFORM_INVERSE] + 1;
    const Int shift_2nd = (g_transformMatrixShift[TRANSFORM_INVERSE] + maxLog2TrDynamicRange - 1) - channelBitDepth;
    const TCoeff clipMinimum = -(1 << maxLog2TrDynamicRange);
    const TCoeff clipMaximum = (1 << maxLog2TrDynamicRange) - 1;

    // dvì 1D inverzní DST  
    xFastInverseDst4x4(dequant, tmp, shift_1st, clipMinimum, clipMaximum);
    xFastInverseDst4x4(tmp, block, shift_2nd, std::numeric_limits<Pel>::min(), std::numeric_limits<Pel>::max());

    // pøepis do 2D matice  4x4
    for (UInt i = 0; i < 4; i++)
    {
        for (UInt j = 0; j < 4; j++)
        {
            resi[i][j] = Pel(block[i * 4 + j]);
        }
    }
}

/// Inverzní operace k xEmbedTriple: pokusí se vrátit trojici koeficientù o krok zpìt pøi zachování smìru zmìny
Void xUndoTriple(TCoeff* coef, UInt w, UInt r0, UInt c0, UInt r1, UInt c1, UInt r2, UInt c2)
{
    const UInt i0 = r0 * w + c0;
    if (coef[i0] == 0)
    {
        return;
    }

    const Int s = (coef[i0] > 0) ? 1 : -1;
    coef[i0] -= s;
    coef[r1 * w + c1] += s;
    coef[r2 * w + c2] -= s;
}

/// Inverzní operace ke speciálnímu Case 5
/// Vrací pevnì danou skupinu koeficientù o jeden krok zpìt
Void xUndoCase5Pattern(TCoeff* coef, UInt w)
{
    // pokud lead (0,0) je nula - neaplikuje se 
    if (coef[0] == 0)
    {
        return;
    }

    // inverzní aktualizace pøes stejnou masku pozic jako ve vkládání Case 5
    const Int s = (coef[0] > 0) ? 1 : -1;
    coef[0] -= s;
    coef[w * 0 + 2] += s;
    coef[w * 0 + 3] -= s;
    coef[w * 2 + 0] += s;
    coef[w * 2 + 2] -= s;
    coef[w * 2 + 3] += s;
    coef[w * 3 + 0] -= s;
    coef[w * 3 + 2] += s;
    coef[w * 3 + 3] -= s;
}

/// Cost funkce pro Case 1
Int xCostCase1(const Pel b[4][4])
{
    Int cost = 0;
    for (UInt i = 0; i < 4; i++)
    {
        cost += abs(Int(b[i][2]) - Int(b[i][3])) + abs(Int(b[i][2]) - Int(b[i][1]));
    }
    return cost;
}

/// Cost funkce pro Case 2 a 3
Int xCostCase23(const Pel b[4][4])
{
    Int cost = 0;
    for (UInt j = 0; j < 4; j++)
    {
        cost += abs(Int(b[2][j]) - Int(b[3][j])) + abs(Int(b[2][j]) - Int(b[1][j]));
    }
    return cost;
}

/// Cost funkce pro Case 5
Int xCostCase5(const Pel b[4][4])
{
    return abs(Int(b[2][2]) - Int(b[1][2])) + abs(Int(b[2][2]) - Int(b[2][3]))
        + abs(Int(b[2][2]) - Int(b[3][2])) + abs(Int(b[2][2]) - Int(b[2][1]));
}

/// Zlepšení kvality
Void Method1DCT_DST::improveQuality(DataHidingExtractContext& ctx)
{
    // naètení blockCase z dat metody
    const Method1EmbedData* m1 = static_cast<const Method1EmbedData*>(ctx.methodData);
    const Int blockCase = m1 ? m1->blockCase : 0;

    // aktivace jen pro relevantní situace:
    // - validní koeficienty a case
    // - ne Case 4
    // - pouze TU 4x4
    // - pouze když byla použita DST
    if (ctx.quantCoeffs == NULL || blockCase <= 0 || blockCase == METHOD1_CASE_4
        || ctx.tuWidth != 4 || ctx.tuHeight != 4 || !ctx.useDST)
    {
        return;
    }

    // pøíprava odkazù na CU/TU, koeficienty, QP parametry a adresu rekonstruovaného TU
    TComDataCU* const pcCU = ctx.cu;
    TComTU* const     rTu = ctx.tu;
    TCoeff* const     piQCoef = ctx.quantCoeffs;
    const QpParam     cQP(*pcCU, COMPONENT_Y);
    const TComRectangle& rect = rTu->getRect(COMPONENT_Y);

    Pel* pRecBase = pcCU->getPic()->getPicYuvRec()->getAddr(
        COMPONENT_Y, pcCU->getCtuRsAddr(), pcCU->getZorderIdxInCtu() + rTu->GetAbsPartIdxTU());
    const UInt recStride = pcCU->getPic()->getPicYuvRec()->getStride(COMPONENT_Y);
    Pel* pRecTU = pRecBase + rect.y0 * recStride + rect.x0;

    // rekonstrukce aktuální predikce
    Pel pred[4][4];
    Pel resiCur[4][4];
    xInvDst4x4ToResidual(piQCoef, resiCur, pcCU, cQP);
    for (UInt i = 0; i < 4; i++)
    {
        for (UInt j = 0; j < 4; j++)
        {
            pred[i][j] = pRecTU[i * recStride + j] - resiCur[i][j];
        }
    }

    // kandidáti
    const Int numCandidates = (blockCase == METHOD1_CASE_5) ? 2 : 16;
    Int       bestCost = MAX_INT;
    TCoeff    bestCoef[16];
    Pel       bestSpatial[4][4];

    // iterace pøes kandidáty
    for (Int k = 0; k < numCandidates; k++)
    {
        TCoeff cand[16];
        for (Int n = 0; n < 16; n++)
        {
            cand[n] = piQCoef[n];
        }

        if (blockCase == METHOD1_CASE_1)
        {
            for (UInt i = 0; i < 4; i++)
            {
                if (k & (1 << i))
                {
                    xUndoTriple(cand, 4, i, 0, i, 2, i, 3);
                }
            }
        }
        else if (blockCase == METHOD1_CASE_2 || blockCase == METHOD1_CASE_3)
        {
            for (UInt j = 0; j < 4; j++)
            {
                if (k & (1 << j))
                {
                    xUndoTriple(cand, 4, 0, j, 2, j, 3, j);
                }
            }
        }
        else if (blockCase == METHOD1_CASE_5 && (k & 1))
        {
            xUndoCase5Pattern(cand, 4);
        }

        Pel resiCand[4][4];
        Pel spatial[4][4];
        xInvDst4x4ToResidual(cand, resiCand, pcCU, cQP);
        for (UInt i = 0; i < 4; i++)
        {
            for (UInt j = 0; j < 4; j++)
            {
                spatial[i][j] = Pel(Int(pred[i][j]) + Int(resiCand[i][j]));
            }
        }

        Int cost = 0;
        switch (blockCase)
        {
        case METHOD1_CASE_1:  cost = xCostCase1(spatial);  break;
        case METHOD1_CASE_2:
        case METHOD1_CASE_3:  cost = xCostCase23(spatial); break;
        case METHOD1_CASE_5:  cost = xCostCase5(spatial);  break;
        default: break;
        }

        if (cost < bestCost)
        {
            bestCost = cost;
            for (Int n = 0; n < 16; n++)
            {
                bestCoef[n] = cand[n];
            }
            for (UInt i = 0; i < 4; i++)
            {
                for (UInt j = 0; j < 4; j++)
                {
                    bestSpatial[i][j] = spatial[i][j];
                }
            }
        }
    }

    // nejlepší kandidát
    for (Int n = 0; n < 16; n++)
    {
        piQCoef[n] = bestCoef[n];
    }
    for (UInt i = 0; i < 4; i++)
    {
        for (UInt j = 0; j < 4; j++)
        {
            pRecTU[i * recStride + j] = bestSpatial[i][j];
        }
    }
}

//! \}
