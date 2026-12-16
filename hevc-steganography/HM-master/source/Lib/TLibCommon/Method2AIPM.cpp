/** \file     Method2AIPM.cpp
    \brief    Metoda 2A: vkládání do intra módù (IPM) pøes STC

*/

#include "Method2AIPM.h"
#include "TComPic.h"
#include "TComTU.h"
#include "SEI.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

//! \ingroup TLibCommon
//! \{


// Váhy beta, omega a ypsilon srovnají tøi složky ceny (obraz, bity, sousedé), aby STC neupøednostòovalo jen jednu z nich
Method2AIPM::Method2AIPM()
    : m_diagPass1KeyOverwrite(0)
    , m_diagCoverVsRecMismatch(0)
    , m_beta(METHOD2A_DEFAULT_BETA)
    , m_omega(METHOD2A_DEFAULT_OMEGA)
    , m_upsilon(METHOD2A_DEFAULT_UPSILON)
    , m_stcHeight(stc_ref::DEFAULT_HEIGHT)
    , m_aggChannelPu()
    , m_aggFrameCount(0)
    , m_payloadOffset(0)
    , m_lastFramePayloadStart(0)
    , m_embeddingPoc(-1)
    , m_originalPayloadBitCount(0)
    , m_totalCapacityBits(0)
    , m_capacityFramesSeen(0)
    , m_plannedIntraFrames(0)
    , m_capacityTruncationApplied(false)
    , m_pass2Active(false)
    , m_pass2EmbedActive(false)
    , m_hasCoverSei(false)
    , m_partitionLockValid(false)
{
    for (UInt ch = 0; ch < 4; ch++)
    {
        m_aggChannelPu[ch] = 0;
    }
    m_payloadBitsPerCh[0] = m_payloadBitsPerCh[1] = m_payloadBitsPerCh[2] = 0;
    for (UInt k = 0; k < 3; k++)
    {
        m_layerBitsPerCh[k][0] = m_layerBitsPerCh[k][1] = 0;
    }
}

Method2AIPM::~Method2AIPM()
{
}

Int Method2AIPM::getMethodId() const
{
    return DATA_HIDING_METHOD_2A_IPM;
}

Void Method2AIPM::embedData(DataHidingEmbedContext& context)
{
    (void)context;
}

Void Method2AIPM::extractData(DataHidingExtractContext& context)
{
    (void)context;
}

// Adresa bloku ve snímku, podle ní se blok najde stejnì v prvním i druhém prùchodu
UInt Method2AIPM::xGlobalPartKey(const TComDataCU* cu, UInt absPartIdx) const
{
    return cu->getCtuRsAddr() * cu->getPic()->getNumPartitionsInCtu()
        + cu->getZorderIdxInCtu() + absPartIdx;
}

UInt64 Method2AIPM::xPackPuGeomKey(UInt globalPartIdx, UChar depth, SChar partSize)
{
    return (static_cast<UInt64>(globalPartIdx) << 16)
        | (static_cast<UInt64>(depth) << 8)
        | static_cast<UInt64>(static_cast<UChar>(partSize));
}

UInt64 Method2AIPM::xPuGeomKey(const TComDataCU* cu, UInt absPartIdx) const
{
    return xPackPuGeomKey(
        xGlobalPartKey(cu, absPartIdx),
        cu->getDepth(absPartIdx),
        static_cast<SChar>(cu->getPartitionSize(absPartIdx)));
}

UInt64 Method2AIPM::xLockKey(UInt globalPartIdx, UInt depth)
{
    return (static_cast<UInt64>(globalPartIdx) << 8)
        | static_cast<UInt64>(depth & 0xFFu);
}

// Najde záznam predikèního bloku
Int Method2AIPM::xFindRecordIdxForPart(const TComDataCU* cu, UInt partIdxCuRelative) const
{
    // Nejdøív pøesná adresa - když soused ukazuje dovnitø vìtšího PU
    const UInt directKey = xGlobalPartKey(cu, partIdxCuRelative);
    std::map<UInt, Int>::const_iterator it = m_absPartIdxToRecordIdx.find(directKey);
    if (it != m_absPartIdxToRecordIdx.end())
    {
        return it->second;
    }

    // když èást leží uvnitø už uloženého PU
    const UInt minCuWidth = cu->getPic()->getMinCUWidth();
    for (size_t i = 0; i < m_records.size(); i++)
    {
        if (m_records[i].cu != cu)
        {
            continue;
        }
        const UInt puAbs = m_records[i].absPartIdx;
        const UInt puSideParts = m_records[i].puSize / minCuWidth;
        const UInt puParts = puSideParts * puSideParts;
        if (partIdxCuRelative >= puAbs && partIdxCuRelative < puAbs + puParts)
        {
            return (Int)i;
        }
    }
    return -1;
}

// Zapíše adresu levého a horního intra souseda - když soused není, zùstane -1
Void Method2AIPM::xFillNeighborRefs(TComDataCU* cu, UInt absPartIdx, Int& leftRef, Int& aboveRef) const
{
    leftRef = -1;
    aboveRef = -1;

    UInt partIdxLT = 0;
    UInt partIdxRT = 0;
    UInt partIdxLB = 0;

    // Rohy aktuálního PU: levý soused se bere od dolního-levého, horní od pravého-horního.
    cu->deriveLeftRightTopIdxGeneral(absPartIdx, 0, partIdxLT, partIdxRT);
    cu->deriveLeftBottomIdxGeneral(absPartIdx, 0, partIdxLB);

    // Levý intra soused
    UInt leftPartIdx = MAX_UINT;
    const TComDataCU* pcLeft = cu->getPULeft(leftPartIdx, partIdxLB);
    if (pcLeft != NULL && leftPartIdx != MAX_UINT && pcLeft->isIntra(leftPartIdx))
    {
        const Int leftRecIdx = xFindRecordIdxForPart(pcLeft, leftPartIdx);
        if (leftRecIdx >= 0)
        {
            const IpmPuRecord& leftRec = m_records[(size_t)leftRecIdx];
            leftRef = (Int)xGlobalPartKey(leftRec.cu, leftRec.absPartIdx);
        }
    }

    // Horní intra soused
    UInt abovePartIdx = MAX_UINT;
    const TComDataCU* pcAbove = cu->getPUAbove(abovePartIdx, partIdxRT, true, false);
    if (pcAbove != NULL && abovePartIdx != MAX_UINT && pcAbove->isIntra(abovePartIdx))
    {
        const Int aboveRecIdx = xFindRecordIdxForPart(pcAbove, abovePartIdx);
        if (aboveRecIdx >= 0)
        {
            const IpmPuRecord& aboveRec = m_records[(size_t)aboveRecIdx];
            aboveRef = (Int)xGlobalPartKey(aboveRec.cu, aboveRec.absPartIdx);
        }
    }
}

// Založí nebo pøepíše záznam intra bloku
Void Method2AIPM::xUpsertPuRecord(TComDataCU* cu, UInt absPartIdx, Int mode)
{
    const UInt globalKey = xGlobalPartKey(cu, absPartIdx);

    Int leftRef = -1;
    Int aboveRef = -1;
    xFillNeighborRefs(cu, absPartIdx, leftRef, aboveRef);

    // Blok už v seznamu je, pøepíše se režim, ceny se vynulují
    std::map<UInt, Int>::iterator it = m_absPartIdxToRecordIdx.find(globalKey);
    if (it != m_absPartIdxToRecordIdx.end())
    {
        IpmPuRecord& rec = m_records[(size_t)it->second];
        rec.cu = cu;
        rec.absPartIdx = absPartIdx;
        rec.puSize = cu->getWidth(absPartIdx);
        rec.mode = mode;
        rec.channel = 0;
        rec.leftRef = leftRef;
        rec.aboveRef = aboveRef;
        rec.rhoPlus = std::numeric_limits<Double>::infinity();
        rec.rhoZero = 0.0;
        rec.rhoMinus = std::numeric_limits<Double>::infinity();
        rec.depth = cu->getDepth(absPartIdx);
        rec.partSize = static_cast<SChar>(cu->getPartitionSize(absPartIdx));
        rec.candPlusValid = false;
        rec.candMinusValid = false;
        return;
    }

    IpmPuRecord rec;
    rec.cu = cu;
    rec.absPartIdx = absPartIdx;
    rec.puSize = cu->getWidth(absPartIdx);
    rec.mode = mode;
    rec.channel = 0;
    rec.leftRef = leftRef;
    rec.aboveRef = aboveRef;
    rec.rhoPlus = std::numeric_limits<Double>::infinity();
    rec.rhoZero = 0.0;
    rec.rhoMinus = std::numeric_limits<Double>::infinity();
    rec.depth = cu->getDepth(absPartIdx);
    rec.partSize = static_cast<SChar>(cu->getPartitionSize(absPartIdx));
    rec.candPlusValid = false;
    rec.candMinusValid = false;

    const Int recordIdx = (Int)m_records.size();
    m_records.push_back(rec);
    m_absPartIdxToRecordIdx[globalKey] = recordIdx;
}

// Kodér hlásí zvolený intra režim
// - první prùchod ho jen uloží
// - druhý prùchod ho nahradí režimem vybraným STC
Bool Method2AIPM::onIntraModeEvaluated(TComDataCU* cu, UInt absPartIdx, UInt partIdx, UInt origMode, UInt& forcedMode)
{
    if (cu == NULL || !cu->isIntra(absPartIdx))
    {
        return false;
    }

    const UInt globalKey = xGlobalPartKey(cu, absPartIdx);

	// První prùchod jen uloží pùvodní režim - který by zvolil bez steganografie
    if (!m_pass2Active)
    {
        const UInt64 puKey = xPuGeomKey(cu, absPartIdx);
        std::map<UInt64, Int>::const_iterator prevIt = m_pass1IPMByKey.find(puKey);
        if (prevIt != m_pass1IPMByKey.end() && prevIt->second != (Int)origMode)
        {
            m_diagPass1KeyOverwrite++;
        }
        m_pass1IPMByKey[puKey] = (Int)origMode;
        xUpsertPuRecord(cu, absPartIdx, (Int)origMode);
        return false;
    }

	// Druhý prùchod
    if (!m_pass2EmbedActive)
    {
        return false;
    }

    // Bez záznamu z prvního prùchodu se režim nesmí pøepsat, strom by se s STC nemusel shodovat
    std::map<UInt, Int>::const_iterator it = m_absPartIdxToRecordIdx.find(globalKey);
    if (it == m_absPartIdxToRecordIdx.end())
    {
        return false;
    }
    const Int recIdx = it->second;

    if (recIdx < 0 || (size_t)recIdx >= m_stegoMode.size())
    {
        return false;
    }

	// Záporný stego mód znamená, že STC pro blok ještì nevybral žádný mód, takže se režim nesmí pøepsat
    if (m_stegoMode[(size_t)recIdx] < 0)
    {
        return false;
    }

	// STC vybral mód, který se má v druhém prùchodu použít - kodér ho pøepíše
    forcedMode = (UInt)m_stegoMode[(size_t)recIdx];
    return true;
}

// Bìhem RDO si kodér pamatuje chybu predikce a poèet bitù pro každý kandidátní režim
Void Method2AIPM::onCandidateModeCost(TComDataCU* cu, UInt absPartIdx,
    UInt candidateMode, Distortion distY, UInt bitsTotal)
{
    if (cu == NULL)
    {
        return;
    }
    const UInt64 puKey = xPuGeomKey(cu, absPartIdx);
    m_candCache[std::make_pair(puKey, (Int)candidateMode)] = std::make_pair(distY, bitsTotal);
}

// Nový intra snímek, vyèistí se seznam blokù a kanálù, zruší se zámek dìlení blokù
Void Method2AIPM::onBeginIntraFrame(TComPic* pcPic)
{
    (void)pcPic;
    m_records.clear();
    m_absPartIdxToRecordIdx.clear();

    for (UInt ch = 0; ch < 4; ch++)
    {
        m_channelMembers[ch].clear();
    }

    m_rhoZ.clear();
    m_candCache.clear();
    m_stegoMode.clear();
    m_pass1IPMByKey.clear();
    m_diagPass1KeyOverwrite = 0;
    m_diagCoverVsRecMismatch = 0;
    m_pass2Active = false;
    m_pass2EmbedActive = false;
    m_hasCoverSei = false;
    m_partitionLock.clear();
    m_partitionLockValid = false;
    m_coverSei = CoverIPM_SEI();
    m_payloadBitsPerCh[0] = m_payloadBitsPerCh[1] = m_payloadBitsPerCh[2] = 0;

    for (UInt k = 0; k < 3; k++)
    {
        m_layerBitsPerCh[k][0] = m_layerBitsPerCh[k][1] = 0;
    }
}

// Zaèátek vkládání ve snímku
Void Method2AIPM::onBeginEmbedding(TComPic* pcPic)
{
    (void)pcPic;
    m_stegoMode.clear();
}

// V listu CU projde predikèní bloky a uloží luma intra režim
Void Method2AIPM::xCollectLeafCuPUs(TComDataCU* pcCU, UInt absPartIdx, UInt depth)
{

    const UInt uiInitTrDepth = pcCU->getPartitionSize(absPartIdx) == SIZE_2Nx2N ? 0 : 1;
    TComTURecurse tuRecurseCU(pcCU, absPartIdx);
    TComTURecurse tuRecursePU(tuRecurseCU, false, (uiInitTrDepth == 0) ? TComTU::DONT_SPLIT : TComTU::QUAD_SPLIT);

    do
    {
        const UInt partOffset = tuRecursePU.GetAbsPartIdxTU();

        if (pcCU->isIntra(partOffset))
        {
            const Int mode = pcCU->getIntraDir(CHANNEL_TYPE_LUMA, partOffset);
            xUpsertPuRecord(pcCU, partOffset, mode);
        }
    } while (tuRecursePU.nextSection(tuRecurseCU));
}

// Projde quadtree CTU, v listech sbírá intra PU, inter uzly pøeskoèí
Void Method2AIPM::xCollectCtuPUs(TComDataCU* pcCU, UInt absPartIdx, UInt depth)
{
    if (!pcCU->getSlice()->isIntra())
    {
        return;
    }

    const TComSPS& sps = *(pcCU->getSlice()->getSPS());

	// Uzel ještì není list, projde potomky
    if (depth < pcCU->getDepth(absPartIdx) && depth < sps.getLog2DiffMaxMinCodingBlockSize())
    {
        const UInt uiQNumParts = (pcCU->getPic()->getNumPartitionsInCtu() >> (depth << 1)) >> 2;
        for (UInt uiPart = 0; uiPart < 4; uiPart++)
        {
            xCollectCtuPUs(pcCU, absPartIdx + uiPart * uiQNumParts, depth + 1);
        }
    }
    else
    {
		// List CU, ale je to inter blok, takže se pøeskoèí
        if (!pcCU->isIntra(absPartIdx))
        {
            return;
        }
        xCollectLeafCuPUs(pcCU, absPartIdx, depth);
    }
}

// Z hotového snímku znovu sesbírá bloky, aby poøadí sedìlo s tím, co se zakóduje
Void Method2AIPM::xFinalizeRecordsFromPicture(TComPic* pcPic)
{
    m_records.clear();
    m_absPartIdxToRecordIdx.clear();

    const UInt numCtus = pcPic->getNumberOfCtusInFrame();
    
    for (UInt ctuRsAddr = 0; ctuRsAddr < numCtus; ctuRsAddr++)
    {
        xCollectCtuPUs(pcPic->getCtu(ctuRsAddr), 0, 0);
    }
}

// Kolik bitù stojí pøepsání intra módu na jiný mód, podle toho, zda je mód v seznamu MPM
UInt Method2AIPM::xRmode(Int mode, TComDataCU* cu, UInt absPartIdx) const
{
    Int preds[NUM_MOST_PROBABLE_MODES];
    Int numMPMFlags = 2;

    // MPM se kóduje 1-2 bity. Režim mimo seznam stojí 5 bitù
    cu->getIntraDirPredictor(absPartIdx, preds, COMPONENT_Y, &numMPMFlags);

    for (UInt i = 0; i < NUM_MOST_PROBABLE_MODES; i++)
    {
        if (mode == preds[i])
        {
            if (numMPMFlags == 1)
            {
                return 1;
            }

            if (i == 0)
            {
                return 1;
            }

            if (i == 1)
            {
                return 2;
            }
            return 2;
        }
    }

    return 5;
}

// Rozdìlí bloky do kanálù 1, 2, 3 tak, aby levý ani horní soused nebyli ve stejném kanálu
// Kanál 0 jsou bloky, které nešlo oddìlit
Void Method2AIPM::xConstructIsolatedChannels()
{
    for (UInt ch = 0; ch < 4; ch++)
    {
        m_channelMembers[ch].clear();
    }

    for (size_t i = 0; i < m_records.size(); i++)
    {
        IpmPuRecord& rec = m_records[i];

        // Kanál levého souseda, 0 = soused není, nebo ještì nemá kanál
        Int leftCh = 0;
        if (rec.leftRef >= 0)
        {
            std::map<UInt, Int>::const_iterator it = m_absPartIdxToRecordIdx.find((UInt)rec.leftRef);
            if (it != m_absPartIdxToRecordIdx.end())
            {
                leftCh = m_records[(size_t)it->second].channel;
            }
        }

        // Kanál horního souseda - nesmí se shodovat s pøiøazeným kanálem
        Int aboveCh = 0;
        if (rec.aboveRef >= 0)
        {
            std::map<UInt, Int>::const_iterator it = m_absPartIdxToRecordIdx.find((UInt)rec.aboveRef);
            if (it != m_absPartIdxToRecordIdx.end())
            {
                aboveCh = m_records[(size_t)it->second].channel;
            }
        }

        // První volný kanál, který nemá levý ani horní soused
        Int assignedCh = 0;
        for (Int ch = 1; ch <= 3; ch++)
        {
            if (ch != leftCh && ch != aboveCh)
            {
                assignedCh = ch;
                break;
            }
        }

        // 0 = nešlo oddìlit od obou sousedù
        rec.channel = assignedCh;
        if (assignedCh >= 0 && assignedCh <= 3)
        {
            m_channelMembers[assignedCh].push_back((UInt)i);
        }
    }

    fprintf(stderr,
        "Method2AIPM xConstructIsolatedChannels: total=%zu ch1=%zu ch2=%zu ch3=%zu ch0=%zu\n",
        m_records.size(),
        m_channelMembers[1].size(),
        m_channelMembers[2].size(),
        m_channelMembers[3].size(),
        m_channelMembers[0].size());
}

// Cena sousedù
// Když má blok stejný režim jako levý nebo horní soused, zmìna by zhoršila MPM souseda
Void Method2AIPM::xComputeInterPUDistortion()
{
    m_rhoZ.assign(m_records.size(), 0.0);

    for (size_t i = 0; i < m_records.size(); i++)
    {
        const IpmPuRecord& cur = m_records[i];

        if (cur.leftRef >= 0)
        {
            std::map<UInt, Int>::const_iterator it = m_absPartIdxToRecordIdx.find((UInt)cur.leftRef);
            if (it != m_absPartIdxToRecordIdx.end())
            {
                const size_t leftIdx = (size_t)it->second;
                const IpmPuRecord& leftRec = m_records[leftIdx];

                // Stejný režim jako aktuální blok: zmìna u souseda by zhoršila jeho MPM
                if (cur.mode == leftRec.mode)
                {
                    m_rhoZ[leftIdx] += 5.0 - (Double)xRmode(leftRec.mode, leftRec.cu, leftRec.absPartIdx);
                }
            }
        }

        if (cur.aboveRef >= 0)
        {
            std::map<UInt, Int>::const_iterator it = m_absPartIdxToRecordIdx.find((UInt)cur.aboveRef);
            if (it != m_absPartIdxToRecordIdx.end())
            {
                const size_t aboveIdx = (size_t)it->second;
                const IpmPuRecord& aboveRec = m_records[aboveIdx];

                if (cur.mode == aboveRec.mode)
                {
                    m_rhoZ[aboveIdx] += 5.0 - (Double)xRmode(aboveRec.mode, aboveRec.cu, aboveRec.absPartIdx);
                }
            }
        }
    }

    Double sumRhoZ = 0.0;
    size_t nonZero = 0;
    for (size_t i = 0; i < m_rhoZ.size(); i++)
    {
        sumRhoZ += m_rhoZ[i];
        if (m_rhoZ[i] != 0.0)
        {
            nonZero++;
        }
    }

    fprintf(stderr,
        "Method2AIPM xComputeInterPUDistortion: sum_rho_z=%.1f non_zero=%zu avg=%.3f\n",
        sumRhoZ, nonZero, m_rhoZ.empty() ? 0.0 : (sumRhoZ / (Double)m_rhoZ.size()));
}

// Režim +1, s pøetoèením z 34 na 2
Int Method2AIPM::xAngularModePlus(Int mode)
{
    if (mode < 2 || mode > 34)
    {
        return -1;
    }
    return (mode == 34) ? 2 : (mode + 1);
}

// Režim -1, s pøetoèením z 2 na 34
Int Method2AIPM::xAngularModeMinus(Int mode)
{
    if (mode < 2 || mode > 34)
    {
        return -1;
    }
    return (mode == 2) ? 34 : (mode - 1);
}

// Vrátí uloženou chybu predikce a poèet bitù pro daný blok a mód, pokud je v cache
Bool Method2AIPM::xLookupCandCache(UInt64 puKey, Int mode, Distortion& dist, UInt& bits) const
{
    std::map<std::pair<UInt64, Int>, std::pair<Distortion, UInt> >::const_iterator it =
        m_candCache.find(std::make_pair(puKey, mode));

    if (it == m_candCache.end())
    {
        return false;
    }

    dist = it->second.first;
    bits = it->second.second;
    return true;
}

// lambda = beta * omega * 2^((QP-12)/3)
Double Method2AIPM::xLambdaForQp(Int qp, Double beta, Double omega)
{
    return beta * omega * pow(2.0, ((Double)qp - 12.0) / 3.0);
}

// Vypíše tabulku lambda pro typická QP - pro ukázku pøi ladìní
Void Method2AIPM::xLogLambdaCalibrationTable(Double beta, Double omega)
{
    static Bool s_logged = false;
    if (s_logged)
    {
        return;
    }
    s_logged = true;

    const Double avgRhoS = (METHOD2A_CALIB_AVG_RHO_S_PLUS + METHOD2A_CALIB_AVG_RHO_S_MINUS) / 2.0;
    const Int qps[] = { 22, 27, 32, 37 };

    fprintf(stderr,
        "Method2AIPM lambda table ( measured avg_rho_s=%.1f avg_rho_r=%.3f @ cfg QP=32):\n",
        avgRhoS, METHOD2A_CALIB_AVG_RHO_R);
    fprintf(stderr, "  QP | lambda(beta=omega=1) | lambda(calibrated) | lambda*rho_r(cal) | rho_s/term\n");
    
    for (UInt qi = 0; qi < 4; qi++)
    {
        const Int    qp = qps[qi];
        const Double lambdaPre = xLambdaForQp(qp, 1.0, 1.0);
        const Double lambdaPost = xLambdaForQp(qp, beta, omega);
        const Double termR = lambdaPost * METHOD2A_CALIB_AVG_RHO_R;
        fprintf(stderr,
            " %2d | %18.3f | %18.3f | %17.3f | %.3fx\n",
            qp, lambdaPre, lambdaPost, termR, avgRhoS / termR);
    }
}

// Spoèítá cenu predikce
Void Method2AIPM::xComputeIntraPUDistortion()
{
    xLogLambdaCalibrationTable(m_beta, m_omega);

    size_t skippedNonAngular = 0;
    size_t missingInCache = 0;
    Double sumRhoPlus = 0.0;
    Double sumRhoMinus = 0.0;
    Double maxRhoPlus = 0.0;
    Double maxRhoMinus = 0.0;
    Double sumRhoSPlus = 0.0;
    Double sumRhoSMinus = 0.0;
    Double maxRhoSPlus = 0.0;
    Double maxRhoSMinus = 0.0;
    Double sumRhoRPlus = 0.0;
    Double sumRhoRMinus = 0.0;
    Double maxRhoRPlus = 0.0;
    Double maxRhoRMinus = 0.0;
    Double sumLambdaRhoRPlus = 0.0;
    Double sumLambdaRhoRMinus = 0.0;
    Double sumUpsilonRhoZ = 0.0;
    Double sumLambda = 0.0;
    Int    sumQp = 0;
    size_t countValidPlus = 0;
    size_t countValidMinus = 0;
    Double minRhoS = 1e300;

    const Double inf = std::numeric_limits<Double>::infinity();
    for (size_t i = 0; i < m_records.size(); i++)
    {
        IpmPuRecord& rec = m_records[i];
        rec.rhoPlus = inf;
        rec.rhoZero = 0.0;
        rec.rhoMinus = inf;
        rec.candPlusValid = false;
        rec.candMinusValid = false;

		// Planar a DC se o 1 neposunou
        if (rec.mode == PLANAR_IDX || rec.mode == DC_IDX)
        {
            skippedNonAngular++;
            continue;
        }

        const Int modePlus = xAngularModePlus(rec.mode);
        const Int modeMinus = xAngularModeMinus(rec.mode);
        const UInt64 puKey = xPackPuGeomKey(
            xGlobalPartKey(rec.cu, rec.absPartIdx),
            rec.depth,
            rec.partSize);

        Distortion distOrig = 0;
        Distortion distPlus = 0;
        Distortion distMinus = 0;
        UInt       bitsOrig = 0;
        UInt       bitsPlus = 0;
        UInt       bitsMinus = 0;

		// Bez RDO se nepodaøilo najít cenu predikce, takže se blok pøeskoèí
        if (!xLookupCandCache(puKey, rec.mode, distOrig, bitsOrig))
        {
            missingInCache++;
            continue;
        }

        const Int qp = rec.cu->getQP(rec.absPartIdx);
        const Double lambda = xLambdaForQp(qp, m_beta, m_omega);
        const Double rhoZTerm = m_upsilon * m_rhoZ[i];
        rec.rhoZero = rhoZTerm;

        const Bool hasPlus = xLookupCandCache(puKey, modePlus, distPlus, bitsPlus);
        const Bool hasMinus = xLookupCandCache(puKey, modeMinus, distMinus, bitsMinus);
        if (!hasPlus || !hasMinus)
        {
            missingInCache++;
        }

        if (hasPlus)
        {
            const Double rhoSPlus = (Double)distPlus - (Double)distOrig;
            const Double rhoRPlus = (Double)((bitsPlus > bitsOrig) ? (bitsPlus - bitsOrig) : (bitsOrig - bitsPlus));
            const Double lambdaRhoRPlus = lambda * rhoRPlus;
            rec.rhoPlus = rhoSPlus + lambdaRhoRPlus + rhoZTerm;
            rec.candPlusValid = true;
            if (rhoSPlus < minRhoS) { minRhoS = rhoSPlus; }
            sumRhoPlus += rec.rhoPlus;
            sumRhoSPlus += rhoSPlus;
            sumRhoRPlus += rhoRPlus;
            sumLambdaRhoRPlus += lambdaRhoRPlus;
            if (rec.rhoPlus > maxRhoPlus) { maxRhoPlus = rec.rhoPlus; }
            if (rhoSPlus > maxRhoSPlus) { maxRhoSPlus = rhoSPlus; }
            if (rhoRPlus > maxRhoRPlus) { maxRhoRPlus = rhoRPlus; }
            countValidPlus++;
        }

        if (hasMinus)
        {
            const Double rhoSMinus = (Double)distMinus - (Double)distOrig;
            const Double rhoRMinus = (Double)((bitsMinus > bitsOrig) ? (bitsMinus - bitsOrig) : (bitsOrig - bitsMinus));
            const Double lambdaRhoRMinus = lambda * rhoRMinus;
            rec.rhoMinus = rhoSMinus + lambdaRhoRMinus + rhoZTerm;
            rec.candMinusValid = true;
            if (rhoSMinus < minRhoS) { minRhoS = rhoSMinus; }
            sumRhoMinus += rec.rhoMinus;
            sumRhoSMinus += rhoSMinus;
            sumRhoRMinus += rhoRMinus;
            sumLambdaRhoRMinus += lambdaRhoRMinus;
            if (rec.rhoMinus > maxRhoMinus) { maxRhoMinus = rec.rhoMinus; }
            if (rhoSMinus > maxRhoSMinus) { maxRhoSMinus = rhoSMinus; }
            if (rhoRMinus > maxRhoRMinus) { maxRhoRMinus = rhoRMinus; }
            countValidMinus++;
        }

        if (hasPlus || hasMinus)
        {
            sumUpsilonRhoZ += rhoZTerm;
            sumLambda += lambda;
            sumQp += qp;
        }
    }

    const Double n = countValidPlus ? (Double)countValidPlus : 1.0;
    const Double avgQp = countValidPlus ? ((Double)sumQp / n) : 0.0;
    const Double avgLambda = countValidPlus ? (sumLambda / n) : 0.0;
    const Double avgRhoS = (sumRhoSPlus + sumRhoSMinus) / (2.0 * n);
    const Double avgLambdaRhoR = (sumLambdaRhoRPlus + sumLambdaRhoRMinus) / (2.0 * n);
    const Double avgUpsilonRhoZ = sumUpsilonRhoZ / n;

    fprintf(stderr,
        "Method2AIPM xComputeIntraPUDistortion: "
        "avg_qp=%.1f avg_lambda=%.3f "
        "avg_rho_s=%.3f avg_lambda_rho_r=%.3f avg_upsilon_rho_z=%.3f "
        "avg_rhoPlus=%.3f max_rhoPlus=%.3f avg_rhoMinus=%.3f max_rhoMinus=%.3f "
        "avg_rho_s_plus=%.3f max_rho_s_plus=%.3f avg_rho_r_plus=%.3f max_rho_r_plus=%.3f "
        "avg_rho_s_minus=%.3f max_rho_s_minus=%.3f avg_rho_r_minus=%.3f max_rho_r_minus=%.3f "
        "skipped_non_angular=%zu missing_cache=%zu\n",
        avgQp,
        avgLambda,
        avgRhoS,
        avgLambdaRhoR,
        avgUpsilonRhoZ,
        countValidPlus ? (sumRhoPlus / (Double)countValidPlus) : 0.0,
        maxRhoPlus,
        countValidMinus ? (sumRhoMinus / (Double)countValidMinus) : 0.0,
        maxRhoMinus,
        countValidPlus ? (sumRhoSPlus / (Double)countValidPlus) : 0.0,
        maxRhoSPlus,
        countValidPlus ? (sumRhoRPlus / (Double)countValidPlus) : 0.0,
        maxRhoRPlus,
        countValidMinus ? (sumRhoSMinus / (Double)countValidMinus) : 0.0,
        maxRhoSMinus,
        countValidMinus ? (sumRhoRMinus / (Double)countValidMinus) : 0.0,
        maxRhoRMinus,
        skippedNonAngular,
        missingInCache);

    if (countValidPlus > 0 && minRhoS < 0.0)
    {
        fprintf(stderr,
            "Method2AIPM WARNING: min(rho_s)=%.3f < 0 (negative syndromatic cost; backlog item)\n",
            minRhoS);
    }
}

// Druhý prùchod, ale ještì se neaplikuje embedding - kodér jen hlásí pùvodní intra módy
Void Method2AIPM::onBeforeTwoPassRedo(TComPic* pcPic)
{
    (void)pcPic;
    m_candCache.clear();
    m_pass2Active = true;
    m_pass2EmbedActive = false;
    fprintf(stderr, "Two-pass: Pass 2 topology pass starts (embedding inactive)\n");
}

// Po druhém prùchodu se zkontroluje, zda se režimy shodují a dají stejnou zprávu
Void Method2AIPM::onAfterTwoPassRedo(TComPic* pcPic)
{
	// Uložení zálohy, protože xFinalizeRecordsFromPicture() je pøepíše
    const std::vector<Int>         savedStego = m_stegoMode;
    const std::vector<IpmPuRecord> savedRecords = m_records;

    logFinalizePuCount(pcPic, "Pass 2b post-embed");

    if (pcPic != NULL && m_partitionLockValid && !savedStego.empty())
    {
        xFinalizeRecordsFromPicture(pcPic);

        size_t modeMismatch = 0;
        size_t binaryMismatch = 0;
        const size_t nUse = std::min(savedRecords.size(), m_records.size());
        for (size_t i = 0; i < nUse; i++)
        {
            if (savedStego[i] < 0)
            {
                continue;
            }

            if (m_records[i].mode != savedStego[i])
            {
                modeMismatch++;
            }

            const Int coverMode = (Int)savedRecords[i].mode;

			// Flip - výmìna z 0 na 1 nebo z 1 na 0, podle toho, zda se režim shoduje s pùvodním
            const Bool expectFlip = (savedStego[i] != coverMode);
            const Bool actualFlip = (m_records[i].mode != coverMode);

            if (expectFlip != actualFlip)
            {
                binaryMismatch++;
            }
        }

        fprintf(stderr,
            "Method2AIPM: Pass 2b syndromal check: mode_mismatch=%zu flip_mismatch=%zu (records=%zu)\n",
            modeMismatch, binaryMismatch, nUse);


        // Extrakce pøes STC by mìla dát stejnou zprávu, jako se zakódovala
        size_t encExtractBits = 0;
        std::vector<int> encExtracted;

        for (UInt k = 1; k <= 3; k++)
        {
            const std::vector<UInt>& members = m_channelMembers[k];
            if (members.empty() || m_payloadBitsPerCh[k - 1] == 0)
            {
                continue;
            }

            const std::vector<int> payload_k = xExtractChannelBits(members, m_layerBitsPerCh[k - 1]);
            encExtractBits += payload_k.size();

            for (size_t bi = 0; bi < payload_k.size(); bi++)
            {
                encExtracted.push_back(payload_k[bi]);
            }
        }

        size_t payloadMatch = 0;
        for (size_t bi = 0; bi < encExtracted.size(); bi++)
        {
            const size_t srcIdx = m_lastFramePayloadStart + bi;

            if (srcIdx < m_payloadBits.size() && encExtracted[bi] == m_payloadBits[srcIdx])
            {
                payloadMatch++;
            }
        }

        fprintf(stderr,
            "Method2AIPM: Pass 2b encoder self-extract via STC: %zu bits (expected %u), payload_match=%zu\n",
            encExtractBits,
            m_coverSei.payload_bits_per_ch[0] + m_coverSei.payload_bits_per_ch[1]
            + m_coverSei.payload_bits_per_ch[2],
            payloadMatch);

		// Vrátí se záloha, aby se nezmìnily záznamy pro další snímky
        m_records = savedRecords;
        m_stegoMode = savedStego;
    }

    m_pass2Active = false;
    m_pass2EmbedActive = false;
    fprintf(stderr, "Two-pass: Pass 2 complete (embedding applied), bitstream finalized\n");
}

// Zapne pøepis režimù
Void Method2AIPM::enablePass2Embed()
{
    m_pass2EmbedActive = true;
    fprintf(stderr, "Two-pass: Pass 2 embed pass starts (m_stegoMode forcing active)\n");
}

// Druhý prùchod je vyžadován, protože se musí zachovat stejná topologie stromu
Bool Method2AIPM::requiresIntraFrameTwoPass() const
{
    return true;
}

// Stejný lock z prvního prùchodu se použije i pro druhý prùchod
Void Method2AIPM::snapPartitionLockFromPicture(TComPic* pcPic)
{
    snapPartitionFromPicture(pcPic);
}

// Diagnostika pro ladìní - vypíše poèet blokù, které se zakódují
Void Method2AIPM::logEmbeddingDiagnostics(TComPic* pcPic, const char* label)
{
    logFinalizePuCount(pcPic, label);
}

// Doèasnì znovu sesbírá PU, vypíše poèet a vrátí pùvodní záznamy
Void Method2AIPM::logFinalizePuCount(TComPic* pcPic, const char* label)
{
    const std::vector<IpmPuRecord> savedRecords = m_records;
    const std::map<UInt, Int>      savedMap = m_absPartIdxToRecordIdx;

    xFinalizeRecordsFromPicture(pcPic);
    fprintf(stderr, "Method2AIPM %s: finalize PU=%zu\n", label, m_records.size());

    m_records = savedRecords;
    m_absPartIdxToRecordIdx = savedMap;
}

// True - když druhý prucho už pøepisuje
Bool Method2AIPM::isPass2EmbeddingActive() const
{
    return m_pass2Active && m_pass2EmbedActive;
}

// True- když druhý prùchod je aktivní a lock je platný
Bool Method2AIPM::isPass2PartitionLocked() const
{
    return m_pass2EmbedActive && m_partitionLockValid;
}

// Druhý prùchod se ptá, jestli se má CU rozdìlit
Bool Method2AIPM::queryLockedCuSplit(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, Bool bBoundary, Bool& rShouldSplit) const
{
	// Bez platného lock nebo CU se nedá rozhodnout, takže se vrátí false
    if (!isPass2PartitionLocked() || cu == NULL)
    {
        return false;
    }

    const UInt64 lockKey = xLockKey(xGlobalPartKey(cu, absPartIdx), uiDepth);
    std::map<UInt64, PartitionLockEntry>::const_iterator it = m_partitionLock.find(lockKey);
    if (it == m_partitionLock.end())
    {
        return false;
    }

    const TComSPS& sps = *(cu->getSlice()->getSPS());

	// Pokud je blok na hranici CTU, tak se musí rozdìlit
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

// povolí jen velikost PU, která byla v prvním prùchodu
Bool Method2AIPM::queryLockedPartSize(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, PartSize trialSize, Bool& rAllow) const
{
    if (!isPass2PartitionLocked() || cu == NULL)
    {
        return false;
    }

    const UInt64 lockKey = xLockKey(xGlobalPartKey(cu, absPartIdx), uiDepth);
    std::map<UInt64, PartitionLockEntry>::const_iterator it = m_partitionLock.find(lockKey);

    if (it == m_partitionLock.end())
    {
        return false;
    }

    if (uiDepth != it->second.depth)
    {
        return false;
    }

	// Jiná velikost PU než byla v prvním prùchodu se nepovolí
    rAllow = (trialSize == static_cast<PartSize>(it->second.partSize));
    return true;
}

// Zapíše jeden uzel stromu do mapy, rekurzivnì projde potomky, pokud je hloubka menší než v prvním prùchodu
Void Method2AIPM::xSnapPartitionRec(TComDataCU* cu, UInt absPartIdx, UInt depth)
{
    if (cu == NULL || !cu->getSlice()->isIntra())
    {
        return;
    }

    const TComSPS& sps = *(cu->getSlice()->getSPS());
    const UInt64 lockKey = xLockKey(xGlobalPartKey(cu, absPartIdx), depth);
    PartitionLockEntry entry;
    entry.depth = cu->getDepth(absPartIdx);
    entry.partSize = static_cast<SChar>(cu->getPartitionSize(absPartIdx));
    m_partitionLock[lockKey] = entry;

    if (depth < entry.depth && depth < sps.getLog2DiffMaxMinCodingBlockSize())
    {
        const UInt uiQNumParts = (cu->getPic()->getNumPartitionsInCtu() >> (depth << 1)) >> 2;
        for (UInt uiPart = 0; uiPart < 4; uiPart++)
        {
            xSnapPartitionRec(cu, absPartIdx + uiPart * uiQNumParts, depth + 1);
        }
    }
}

// Uloží dìlení blokù z prvního prùchodu, aby se ve druhém prùchodu zachovala stejná struktura
Void Method2AIPM::snapPartitionFromPicture(TComPic* pcPic)
{
    m_partitionLock.clear();
    m_partitionLockValid = false;

    if (pcPic == NULL || !pcPic->getSlice(0)->isIntra())
    {
        return;
    }

    const UInt numCtus = pcPic->getNumberOfCtusInFrame();
    for (UInt ctuRsAddr = 0; ctuRsAddr < numCtus; ctuRsAddr++)
    {
		// Koøen stromu CTU se uloží, potomci se uloží rekurzivnì
        xSnapPartitionRec(pcPic->getCtu(ctuRsAddr), 0, 0);
    }

    m_partitionLockValid = !m_partitionLock.empty();
    fprintf(stderr,
        "Method2AIPM: Pass 2a partition snapshot saved (%zu CU nodes)\n",
        m_partitionLock.size());
}

// Kodér: po prvním prùchodu spoèítá kanály, ceny, STC a SEI s délkami
// Dekodér: sesbírá intra režimy, udìlá stejné kanály a vytáhne zprávu ze STC
Void Method2AIPM::processPicture(TComPic* pcPic, Bool isEncoder)
{
    if (pcPic == NULL || !pcPic->getSlice(0)->isIntra())
    {
        return;
    }

    if (isEncoder)
    {
		// První prùchod se musí provést, aby se sesbíraly intra módy a spoèítaly kanály
        if (!m_pass2Active)
        {
            fprintf(stderr, "Method2AIPM encoder: Pass 1 processPicture skipped (no STC)\n");
            return;
        }

		// Poøadí zpracování: 
        // sesbírat bloky, spoèítat kanály, spoèítat ceny, spoèítat kapacitu, spustit STC, uložit SEI
        onBeginEmbedding(pcPic);
        m_embeddingPoc = pcPic->getPOC();
        xFinalizeRecordsFromPicture(pcPic);
        m_stegoMode.assign(m_records.size(), -1);
        xConstructIsolatedChannels();
        xComputeInterPUDistortion();
        xComputeIntraPUDistortion();
        xAccumulateCapacityAndTruncate(pcPic->getPOC());
        xRunSTCPerChannel();
        xLogPostEmbedDiagnostics();
        xStorePayloadMetaToSEI();

        fprintf(stderr,
            "Method2AIPM encoder POC %d: payload_bits_per_ch m1=%u m2=%u m3=%u "
            "(global_offset=%zu/%zu)\n",
            pcPic->getPOC(),
            m_coverSei.payload_bits_per_ch[0],
            m_coverSei.payload_bits_per_ch[1],
            m_coverSei.payload_bits_per_ch[2],
            m_payloadOffset,
            m_payloadBits.size());

        return;
    }

	// Dekoder: sesbírá se stejný poèet blokù, spoèítají kanály a spustí se STC pro extrakci
    m_records.clear();
    m_absPartIdxToRecordIdx.clear();

    for (UInt ch = 0; ch < 4; ch++)
    {
        m_channelMembers[ch].clear();
    }

    xFinalizeRecordsFromPicture(pcPic);

    fprintf(stderr,
        "Method2AIPM decoder: collected %zu intra PU records from final IPM\n",
        m_records.size());
    xConstructIsolatedChannels();

    fprintf(stderr,
        "Method2AIPM decoder: channels ch1=%zu ch2=%zu ch3=%zu\n",
        m_channelMembers[1].size(), m_channelMembers[2].size(), m_channelMembers[3].size());

    const size_t bitsBefore = m_extractedBits.size();
    xExtractPayloadViaSTC(pcPic);
    const size_t frameBits = m_extractedBits.size() - bitsBefore;

    fprintf(stderr,
        "Method2AIPM decoder POC %d: extracted %zu bits\n",
        pcPic->getPOC(), frameBits);
}

// Nastavení vstupního souboru s payload a výstupního souboru
Void Method2AIPM::configure(const std::string& payloadFile, const std::string& outputFile)
{
    m_payloadFile = payloadFile;
    m_outputFile = outputFile;

    for (UInt ch = 0; ch < 4; ch++)
    {
        m_aggChannelPu[ch] = 0;
    }

    m_aggFrameCount = 0;
    m_payloadOffset = 0;
    m_lastFramePayloadStart = 0;
    m_originalPayloadBitCount = 0;
    m_totalCapacityBits = 0;
    m_capacityFramesSeen = 0;
    m_plannedIntraFrames = 0;
    m_capacityTruncationApplied = false;
    xLoadPayloadBits();
    m_originalPayloadBitCount = m_payloadBits.size();

    fprintf(stderr,
        "Method2AIPM configure: '%s' loaded: %zu bits (%zu bytes)\n",
        m_payloadFile.c_str(),
        m_originalPayloadBitCount,
        (m_originalPayloadBitCount + 7) / 8);
}

// kolik intra snímkù se má použít pro odhad kapacity a rozdìlení payload do kanálù
Void Method2AIPM::setPlannedIntraFrames(UInt numFrames)
{
    m_plannedIntraFrames = numFrames;
    fprintf(stderr,
        "Method2AIPM: planned intra frames for capacity budget = %u\n",
        m_plannedIntraFrames);
}

// Na konci kódování se vypíše, kolik bitù se zakódovalo a kolik zbylo
Void Method2AIPM::onEncodeSessionEnd()
{
    if (m_originalPayloadBitCount == 0)
    {
        return;
    }

    const std::size_t embeddedBits = m_payloadOffset;
    const double      embedPct = 100.0 * (double)embeddedBits / (double)m_originalPayloadBitCount;
    
    fprintf(stderr,
        "Method2AIPM encode session: steganographic capacity=%zu bits, "
        "payload loaded=%zu bits, embedded=%zu bits (%.1f%%)\n",
        m_totalCapacityBits,
        m_originalPayloadBitCount,
        embeddedBits,
        embedPct);

    if (embeddedBits < m_originalPayloadBitCount)
    {
        fprintf(stderr,
            "WARNING: %zu payload bits (%.1f%%) were NOT embedded - "
            "secret exceeds total channel capacity across %u frame(s)\n",
            m_originalPayloadBitCount - embeddedBits,
            100.0 - embedPct,
            m_capacityFramesSeen);
    }
}

// Naète payload z externího souboru
Void Method2AIPM::xLoadPayloadBits()
{
    m_payloadBits.clear();

    if (m_payloadFile.empty())
    {
        return;
    }

    FILE* fp = fopen(m_payloadFile.c_str(), "rb");
    if (fp == NULL)
    {
        fprintf(stderr, "Method2AIPM: unable to open payload file '%s'\n", m_payloadFile.c_str());
        return;
    }

    int byteVal = 0;
    while ((byteVal = fgetc(fp)) != EOF)
    {
        const unsigned char b = (unsigned char)byteVal;

		// MSB prvního bajtu je první bit
        for (int bitPos = 7; bitPos >= 0; bitPos--)
        {
            m_payloadBits.push_back((b >> bitPos) & 1);
        }
    }
    fclose(fp);
    fprintf(stderr, "Method2AIPM: loaded payload file '%s' bits=%zu\n",
        m_payloadFile.c_str(), m_payloadBits.size());
}

// True - pokud je mód v rozsahu 0..34, jinak false
Bool Method2AIPM::xIsValidIpm(Int mode)
{
    return mode >= 0 && mode <= 34;
}

// Cover režim pro daný blok. Když chybí, vezme se režim uložený v záznamu
Int Method2AIPM::xCoverMode(const IpmPuRecord& rec) const
{
    const UInt64 puKey = xPackPuGeomKey(
        xGlobalPartKey(rec.cu, rec.absPartIdx),
        rec.depth,
        rec.partSize);
    std::map<UInt64, Int>::const_iterator it = m_pass1IPMByKey.find(puKey);

    if (it != m_pass1IPMByKey.end())
    {
        return it->second;
    }

    return rec.mode;
}

// Sestaví trojici cen pro daný blok, podle toho, zda jsou sousední módy platné a zda se dají použít
Void Method2AIPM::xFillPm1Costs(const IpmPuRecord& rec, float costs3[3]) const
{
    const float wet = std::numeric_limits<float>::infinity();
    const Int cover = xCoverMode(rec);

    costs3[0] = wet;
    costs3[1] = 0.f;
    costs3[2] = wet;

    if (cover == PLANAR_IDX || cover == DC_IDX || !xIsValidIpm(cover))
    {
        return;
    }

    costs3[1] = std::isfinite(rec.rhoZero) ? (float)rec.rhoZero : 0.f;

    if (rec.candMinusValid && std::isfinite(rec.rhoMinus)
        && xIsValidIpm(cover - 1)
        && !(cover == 2 && xAngularModeMinus(cover) != cover - 1))
    {
        costs3[0] = (float)rec.rhoMinus;
    }

    if (rec.candPlusValid && std::isfinite(rec.rhoPlus)
        && xIsValidIpm(cover + 1)
        && !(cover == 34 && xAngularModePlus(cover) != cover + 1))
    {
        costs3[2] = (float)rec.rhoPlus;
    }

    float finiteMin = wet;
    for (int t = 0; t < 3; t++)
    {
        if (costs3[t] < finiteMin)
        {
            finiteMin = costs3[t];
        }
    }

    if (finiteMin == wet)
    {
        costs3[1] = 0.f;
        return;
    }

	// STC nesmí mít záporné ceny, proto se posunou všechny ceny o nejmenší cenu, aby byla nejmenší cena 0
    if (finiteMin < 0.f)
    {
        for (int t = 0; t < 3; t++)
        {
            if (costs3[t] != wet)
            {
                costs3[t] -= finiteMin;
            }
        }
    }
}

Void Method2AIPM::xComputeChannelEntropyBounds(const std::vector<float>& costs_k, std::size_t coverN,
    std::size_t& outNwet, std::size_t& outN1, std::size_t& outN2, std::size_t& outNzero, Double& outHmax)
{
    outNwet = 0;
    outN1 = 0;
    outN2 = 0;
    outNzero = 0;
    outHmax = 0.0;
    const Double log2Of3 = std::log(3.0) / std::log(2.0);

    for (std::size_t i = 0; i < coverN; i++)
    {
        std::size_t finiteCount = 0;
        for (std::size_t t = 0; t < 3; t++)
        {
            if (std::isfinite(costs_k[3 * i + t]))
            {
                finiteCount++;
            }
        }
        if (finiteCount == 0)
        {
            outNzero++;
        }
        else if (finiteCount == 1)
        {
            outNwet++;
        }
        else if (finiteCount == 2)
        {
            outN1++;
            outHmax += 1.0;
        }
        else
        {
            outN2++;
            outHmax += log2Of3;
        }
    }
}

// Nejvìtší poèet bitù, které se dají zakódovat do STC pro daný kanál
std::size_t Method2AIPM::xMaxStcPayloadForCover(std::size_t coverN, uint32_t height)
{
    (void)height;
    if (coverN == 0)
    {
        return 0;
    }

    return coverN;
}

// Souèet kapacity všech tøí kanálù pro daný snímek
std::size_t Method2AIPM::xComputeFrameCapacity() const
{
    std::size_t total = 0;
    for (UInt k = 1; k <= 3; k++)
    {
        total += xMaxStcPayloadForCover(m_channelMembers[k].size(), m_stcHeight);
    }

    return total;
}

// pøiète kapacitu pro daný snímek do celkové kapacity a pøípadnì zkrátí payload, pokud je pøíliš velký
Void Method2AIPM::xAccumulateCapacityAndTruncate(Int poc)
{
    const std::size_t capCh[3] = {
        xMaxStcPayloadForCover(m_channelMembers[1].size(), m_stcHeight),
        xMaxStcPayloadForCover(m_channelMembers[2].size(), m_stcHeight),
        xMaxStcPayloadForCover(m_channelMembers[3].size(), m_stcHeight)
    };
    const std::size_t frameCap = capCh[0] + capCh[1] + capCh[2];
    m_totalCapacityBits += frameCap;
    m_capacityFramesSeen++;

    fprintf(stderr,
        "Method2AIPM xComputeTotalCapacity: POC %d frame_capacity=%zu "
        "(ch1=%zu ch2=%zu ch3=%zu) running_total=%zu payload=%zu\n",
        poc,
        frameCap,
        capCh[0],
        capCh[1],
        capCh[2],
        m_totalCapacityBits,
        m_payloadBits.size());

	// Na prvním snímku se vypíše varování, pokud je payload vìtší než odhadovaná kapacita
    if (poc == 0 && m_plannedIntraFrames > 0
        && m_payloadBits.size() > frameCap * static_cast<std::size_t>(m_plannedIntraFrames))
    {
        fprintf(stderr,
            "WARNING: payload (%zu bits) likely exceeds estimated capacity "
            "(~%zu bits = %u frames x %zu bits/frame)\n",
            m_payloadBits.size(),
            frameCap * static_cast<std::size_t>(m_plannedIntraFrames),
            m_plannedIntraFrames,
            frameCap);
    }

    if (m_plannedIntraFrames == 0 || m_capacityFramesSeen < m_plannedIntraFrames)
    {
        return;
    }

    fprintf(stderr,
        "Method2AIPM: total capacity = %zu bits, payload = %zu bits\n",
        m_totalCapacityBits,
        m_originalPayloadBitCount);

    if (!m_capacityTruncationApplied && m_payloadBits.size() > m_totalCapacityBits)
    {
        fprintf(stderr,
            "WARNING: payload too large. Truncating %zu -> %zu bits (%.1f%% of secret)\n",
            m_payloadBits.size(),
            m_totalCapacityBits,
            m_totalCapacityBits > 0
            ? 100.0 * (double)m_totalCapacityBits / (double)m_originalPayloadBitCount
            : 0.0);

		// Konec payloadu se zkrátí, aby se vešel do odhadované kapacity
        m_payloadBits.resize(m_totalCapacityBits);
        m_capacityTruncationApplied = true;
    }
}

// Každý kanál se zpracuje samostatnì, spoèítají se ceny, spustí se STC a uloží se poèet zakódovaných bitù
Void Method2AIPM::xRunSTCPerChannel()
{
    if (m_payloadBits.empty())
    {
        xLoadPayloadBits();
    }

    m_lastFramePayloadStart = m_payloadOffset;
    const std::size_t totalBits = m_payloadBits.size();
    const std::size_t remainingAtStart = (m_payloadOffset < totalBits)
        ? (totalBits - m_payloadOffset) : 0;

    fprintf(stderr,
        "=== Method2AIPM embedding start, official ML-STC h=%u ===\n",
        m_stcHeight);
    fprintf(stderr,
        "Embedding: total_payload_bits=%zu global_offset=%zu remaining=%zu\n",
        totalBits, m_payloadOffset, remainingAtStart);

    std::size_t framePayloadOffset = m_payloadOffset;
    Double      sumCost = 0.0;
    Double      baselineZero = 0.0;
    size_t      countPlus = 0;
    size_t      countZero = 0;
    size_t      countMinus = 0;
    size_t      nonZeroActs = 0;
    m_payloadBitsPerCh[0] = m_payloadBitsPerCh[1] = m_payloadBitsPerCh[2] = 0;

    for (UInt k = 0; k < 3; k++)
    {
        m_layerBitsPerCh[k][0] = m_layerBitsPerCh[k][1] = 0;
    }

    for (UInt k = 1; k <= 3; k++)
    {
        const std::vector<UInt>& members = m_channelMembers[k];
        const std::size_t        coverN = members.size();
        const std::size_t available = (framePayloadOffset < totalBits)
            ? (totalBits - framePayloadOffset) : 0;

        std::vector<int>   cover_k(coverN, 0);
        std::vector<float> costs_k(3 * coverN, 0.f);

        for (std::size_t i = 0; i < coverN; i++)
        {
            const UInt         recIdx = members[i];
            const IpmPuRecord& rec = m_records[recIdx];

			// Cover je pùvodní intra mód, pokud je platný, jinak se vezme mód uložený v záznamu
            cover_k[i] = xCoverMode(rec);
            if (cover_k[i] != rec.mode)
            {
                m_diagCoverVsRecMismatch++;
            }
            float triplet[3];
            xFillPm1Costs(rec, triplet);
            costs_k[3 * i + 0] = triplet[0];
            costs_k[3 * i + 1] = triplet[1];
            costs_k[3 * i + 2] = triplet[2];
            baselineZero += rec.rhoZero;
        }

        if (coverN == 0)
        {
            m_payloadBitsPerCh[k - 1] = 0;
            fprintf(stderr,
                "Channel %u: cover_size=0 max_payload_bits=0 payload_request=0 (skipped)\n",
                k);
            continue;
        }

        const std::size_t maxEmbed = xMaxStcPayloadForCover(coverN, m_stcHeight);
        const std::size_t mk = (available > 0)
            ? std::min(maxEmbed, available) : 0;

        std::size_t nWet = 0, n1 = 0, n2 = 0, nZero = 0;
        Double hMax = 0.0;
        xComputeChannelEntropyBounds(costs_k, coverN, nWet, n1, n2, nZero, hMax);
        const std::size_t nUsable = n1 + n2;
        if (nZero > 0)
        {
            fprintf(stderr,
                "Method2AIPM WARNING: POC %d ch %u has %zu positions with 0 finite costs (treated unusable)\n",
                m_embeddingPoc, k, nZero);
        }

        const std::size_t mEntLimit = (hMax > 1.0)
            ? static_cast<std::size_t>(std::floor(hMax - 1.0)) : 0;

        if (mk == 0 || nUsable == 0 || mEntLimit == 0)
        {
            const char* skipReason = (mk == 0) ? "no_remaining_payload" : "zero_usable_or_entropy";
            fprintf(stderr,
                "Channel %u (POC %d): N=%zu Nwet=%zu N1=%zu N2=%zu Nzero=%zu Nusable=%zu Hmax=%.2f "
                "req_mk=%zu init_mk=0 final_mk=0 branch=none attempts=0 ok=1 reason=%s\n",
                k, m_embeddingPoc, coverN, nWet, n1, n2, nZero, nUsable, hMax, mk, skipReason);
            m_payloadBitsPerCh[k - 1] = 0;
            continue;
        }

        const std::size_t channelStartOffset = framePayloadOffset;
        std::size_t tryMk = mk;
        const char* clampReason = "none";
        if (tryMk == coverN)
        {
            if (mEntLimit < coverN)
            {
                tryMk = std::min(mEntLimit, nUsable);
                clampReason = "hmax_below_coverN_clamped_to_leftover_nUsable";
            }
        }
        else if (tryMk > nUsable)
        {
            tryMk = nUsable;
            clampReason = "leftover_clamped_to_nUsable";
        }

        const std::size_t initMk = tryMk;
        stc_ref::Pm1EmbedResult result;
        Bool channelOk = false;
        std::size_t attempts = 0;
        const char* usedBranch = "none";
        const char* finalReason = clampReason;

        while (tryMk > 0)
        {
            attempts++;
            const Bool useMlStc = (tryMk == coverN);
            usedBranch = useMlStc ? "ML-STC" : "leftover-LSB";

            std::vector<uint8_t> payload_k((std::size_t)tryMk);
            for (std::size_t bi = 0; bi < tryMk; bi++)
            {
                payload_k[bi] = (uint8_t)(m_payloadBits[channelStartOffset + bi] & 1);
            }
            result = stc_ref::pm1_embed(cover_k, costs_k, payload_k, m_stcHeight);

            if (result.ok && result.embedded_bits > 0)
            {
                channelOk = true;
                if (result.embedded_bits < tryMk)
                {
                    fprintf(stderr,
                        "Method2AIPM: channel %u shortened payload %zu -> %u bits\n",
                        k, tryMk, result.embedded_bits);
                    finalReason = (attempts > 1) ? "stc_retry_and_shortened" : "stc_internal_shortened";
                }
                break;
            }

            if (tryMk == 1)
            {
                finalReason = "stc_failed_at_1bit";
                break;
            }

            std::size_t nextMk = useMlStc
                ? std::min(coverN - 1, nUsable)
                : (tryMk * 3) / 4;
            if (nextMk >= tryMk)
            {
                nextMk = tryMk / 2;
            }
            if (nextMk == 0)
            {
                finalReason = "stc_reduced_to_zero";
                break;
            }
            fprintf(stderr,
                "Method2AIPM: payload too large for channel %u (%zu bits, branch=%s), reducing to %zu...\n",
                k, tryMk, usedBranch, nextMk);
            finalReason = "stc_failed_retry_reduced";
            tryMk = nextMk;
        }

        size_t flips = 0;
        for (std::size_t i = 0; i < coverN && i < result.stego.size(); i++)
        {
            if (result.stego[i] != cover_k[i])
            {
                flips++;
            }
        }

        fprintf(stderr,
            "Channel %u (POC %d): N=%zu Nwet=%zu N1=%zu N2=%zu Nzero=%zu Nusable=%zu Hmax=%.2f "
            "req_mk=%zu init_mk=%zu final_mk=%u (L0=%u L1=%u) branch=%s attempts=%zu cost=%.1f flips=%zu ok=%d reason=%s\n",
            k, m_embeddingPoc, coverN, nWet, n1, n2, nZero, nUsable, hMax,
            mk, initMk, result.embedded_bits, result.num_msg_bits[0], result.num_msg_bits[1],
            usedBranch, attempts, result.distortion, flips, channelOk ? 1 : 0, finalReason);

        if (!channelOk)
        {
            fprintf(stderr, "Method2AIPM: Channel %u embedding failed\n", k);
            m_payloadBitsPerCh[k - 1] = 0;
            continue;
        }

        const uint32_t used = result.embedded_bits;
        framePayloadOffset = channelStartOffset + used;
        m_payloadBitsPerCh[k - 1] = used;
        m_layerBitsPerCh[k - 1][0] = result.num_msg_bits[0];
        m_layerBitsPerCh[k - 1][1] = result.num_msg_bits[1];

		// Kontrola: extrakce pøes STC by mìla dát stejnou zprávu, jako se zakódovala
        const std::vector<uint8_t> roundtrip = stc_ref::ml_extract(result.stego, result.num_msg_bits, m_stcHeight);
        size_t rtMatch = 0;
        for (size_t bi = 0; bi < roundtrip.size() && (channelStartOffset + bi) < m_payloadBits.size(); bi++)
        {
            if ((int)roundtrip[bi] == m_payloadBits[channelStartOffset + bi])
            {
                rtMatch++;
            }
        }

        fprintf(stderr,
            "Channel %u: blind STC roundtrip %zu/%u\n",
            k, rtMatch, used);

        sumCost += result.distortion;

		// Zapsaní výsledkù do m_stegoMode, aby se použily pøi druhém prùchodu
        for (std::size_t i = 0; i < members.size() && i < result.stego.size(); i++)
        {
            const UInt recIdx = members[i];
            Int stegoMode = result.stego[i];
            if (!xIsValidIpm(stegoMode))
            {
                stegoMode = cover_k[i];
            }
            if ((cover_k[i] == PLANAR_IDX || cover_k[i] == DC_IDX) && stegoMode != cover_k[i])
            {
                fprintf(stderr,
                    "Method2AIPM ERROR: STC mutated Planar/DC cover=%d -> stego=%d at rec=%u\n",
                    cover_k[i], stegoMode, recIdx);
                stegoMode = cover_k[i];
            }

            m_stegoMode[recIdx] = stegoMode;
            const Int d = stegoMode - cover_k[i];

            if (d > 0)
            {
                countPlus++;
                nonZeroActs++;
            }
            else if (d < 0)
            {
                countMinus++;
                nonZeroActs++;
            }
            else
            {
                countZero++;
            }
        }
    }

    m_payloadOffset = framePayloadOffset;
    fprintf(stderr,
        "Method2AIPM Pass 2 encoder POC %d: payload_offset_start=%zu offset_end=%zu\n",
        m_embeddingPoc,
        m_lastFramePayloadStart,
        m_payloadOffset);

    fprintf(stderr,
        "Embedding frame complete: embedded %zu bits (offset %zu -> %zu / %zu)\n",
        m_payloadOffset - m_lastFramePayloadStart,
        m_lastFramePayloadStart,
        m_payloadOffset,
        totalBits);

    fprintf(stderr,
        "Total embedding complete: m_stegoMode.size=%zu sum_cost=%.1f baseline_zero_cost=%.1f "
        "actions(+1/orig/-1)=%zu/%zu/%zu non_zero_actions=%zu\n",
        m_stegoMode.size(),
        sumCost,
        baselineZero,
        countPlus,
        countZero,
        countMinus,
        nonZeroActs);

    fprintf(stderr,
        "Embedding ready for Pass 2 embed: m_stegoMode.size=%zu, non_zero_actions=%zu\n",
        m_stegoMode.size(), nonZeroActs);
}

// Jedno volání pro každý kanál, aby se extrahovala zpráva pøes STC
std::vector<int> Method2AIPM::xExtractChannelBits(const std::vector<UInt>& members, const uint32_t layerBits[2]) const
{
    std::vector<int> out;
    if (members.empty() || (layerBits[0] + layerBits[1]) == 0)
    {
        return out;
    }

	// Sestaví se vektor stego módù pro daný kanál, podle toho, jaké módy byly zakódovány
    std::vector<int> stego_k(members.size(), 0);

    for (std::size_t i = 0; i < members.size(); i++)
    {
        const UInt recIdx = members[i];
        stego_k[i] = (recIdx < m_records.size()) ? m_records[recIdx].mode : 0;
    }
    const std::vector<uint8_t> bits = stc_ref::ml_extract(stego_k, layerBits, m_stcHeight);
    out.reserve(bits.size());

    for (size_t bi = 0; bi < bits.size(); bi++)
    {
        out.push_back((int)(bits[bi] & 1u));
    }
    return out;
}

// Do SEI se uloží poèet zakódovaných bitù pro každý kanál a poèet bitù v každé vrstvì
Void Method2AIPM::xStorePayloadMetaToSEI()
{
    m_coverSei = CoverIPM_SEI();
    for (UInt k = 0; k < 3; k++)
    {
        m_coverSei.payload_bits_per_ch[k] = m_payloadBitsPerCh[k];
        m_coverSei.layer1_bits_per_ch[k] = m_layerBitsPerCh[k][1];
    }

    m_hasCoverSei = true;

    fprintf(stderr,
        "Method2AIPM: SEI payload lengths (no cover IPM): m1=%u m2=%u m3=%u "
        "layer1=(%u,%u,%u)\n",
        m_coverSei.payload_bits_per_ch[0],
        m_coverSei.payload_bits_per_ch[1],
        m_coverSei.payload_bits_per_ch[2],
        m_coverSei.layer1_bits_per_ch[0],
        m_coverSei.layer1_bits_per_ch[1],
        m_coverSei.layer1_bits_per_ch[2]);
}

// Pøedá SEI s délkami zakódovaných bitù
SEIUserDataUnregistered* Method2AIPM::takeCoverIPM_SEI()
{
    if (!m_hasCoverSei)
    {
        return NULL;
    }
    m_hasCoverSei = false;
    return m_coverSei.createUserDataSEI();
}

// Dekoder: extrahuje payload z kanálù pøes STC, podle toho, kolik bitù je uvedeno v SEI
Void Method2AIPM::xExtractPayloadViaSTC(TComPic* pcPic)
{
    CoverIPM_SEI seiMeta;
    
	// Bez SEI s délkami se nedá extrahovat zpráva, protože není jasné, kolik bitù se má z každého kanálu vytáhnout
    if (!CoverIPM_SEI::parseFromSEIMessages(pcPic->getSEIs(), seiMeta))
    {
        fprintf(stderr, "Method2AIPM decoder: payload-length SEI missing\n");
        return;
    }

    const size_t bitsBefore = m_extractedBits.size();
    for (UInt k = 1; k <= 3; k++)
    {
        const std::vector<UInt>& members = m_channelMembers[k];
        const uint32_t total = seiMeta.payload_bits_per_ch[k - 1];
        const uint32_t l1 = seiMeta.layer1_bits_per_ch[k - 1];
        uint32_t layerBits[2] = { 0, l1 };

		// Pokud je celkový poèet bitù vìtší než poèet bitù v L1, tak se zbytek dá do L0
        if (total >= l1)
        {
            layerBits[0] = total - l1;
        }

        if (members.empty() || total == 0)
        {
            continue;
        }

        const std::vector<int> payload_k = xExtractChannelBits(members, layerBits);
        fprintf(stderr,
            "Method2AIPM decoder: channel %u blind extract cover=%zu payload=%u got=%zu\n",
            k, members.size(), total, payload_k.size());

        for (size_t bi = 0; bi < payload_k.size(); bi++)
        {
            m_extractedBits.push_back(payload_k[bi]);
        }
    }

    fprintf(stderr,
        "Method2AIPM decoder: extracted %zu bits via blind STC (H * P(y))\n",
        m_extractedBits.size() - bitsBefore);

}

// Vrátí název akce podle stego módu a cover módu, pokud je platný
const char* Method2AIPM::xActionNameFromStego(const IpmPuRecord& rec, Int stegoMode, Method2Action* outAct)
{
    if (outAct != NULL)
    {
        *outAct = Method2Action::Zero;
    }

    if (stegoMode < 0)
    {
        return "unset";
    }
    const Int cover = rec.mode;

    if (stegoMode == cover)
    {
        if (outAct != NULL)
        {
            *outAct = Method2Action::Zero;
        }
        return "orig";
    }

    if (stegoMode == cover + 1 || (xAngularModePlus(cover) >= 0 && stegoMode == xAngularModePlus(cover)))
    {
        if (outAct != NULL)
        {
            *outAct = Method2Action::Plus;
        }
        return "+1";
    }

    if (stegoMode == cover - 1 || (xAngularModeMinus(cover) >= 0 && stegoMode == xAngularModeMinus(cover)))
    {
        if (outAct != NULL)
        {
            *outAct = Method2Action::Minus;
        }
        return "-1";
    }

    if (outAct != NULL)
    {
        *outAct = Method2Action::Zero;
    }

    return "invalid";
}

// Vypíše statistiku po zakódování snímku, kolik blokù bylo v každém kanálu a kolik se zakódovalo bitù
Void Method2AIPM::xLogPostEmbedDiagnostics()
{
    m_aggFrameCount++;
    for (UInt ch = 0; ch < 4; ch++)
    {
        m_aggChannelPu[ch] += (UInt64)m_channelMembers[ch].size();
    }

    fprintf(stderr,
        "Channel PU this frame: ch1=%zu ch2=%zu ch3=%zu ch0=%zu\n",
        m_channelMembers[1].size(),
        m_channelMembers[2].size(),
        m_channelMembers[3].size(),
        m_channelMembers[0].size());

    fprintf(stderr,
        "Statistics  ( %u frames): "
        "Ch1=%llu PU, Ch2=%llu PU, Ch3=%llu PU, Ch0=%llu PU\n",
        m_aggFrameCount,
        (unsigned long long)m_aggChannelPu[1],
        (unsigned long long)m_aggChannelPu[2],
        (unsigned long long)m_aggChannelPu[3],
        (unsigned long long)m_aggChannelPu[0]);

    Double baselineCostActual = 0.0;
    for (UInt ch = 1; ch <= 2; ch++)
    {
        for (size_t mi = 0; mi < m_channelMembers[ch].size(); mi++)
        {
            const UInt recIdx = m_channelMembers[ch][mi];
            baselineCostActual += m_records[recIdx].rhoZero;
        }
    }

    Double achievedCost = 0.0;
    size_t invalidMode = 0;
    size_t invalidAct = 0;

    for (size_t i = 0; i < m_records.size(); i++)
    {
        if (m_stegoMode[i] < 0)
        {
            continue;
        }

        if (m_stegoMode[i] < 0 || m_stegoMode[i] > 34)
        {
            fprintf(stderr,
                "Method2AIPM WARNING: invalid stego_mode=%d at PU i=%zu (orig=%d)\n",
                m_stegoMode[i], i, m_records[i].mode);
            invalidMode++;
            continue;
        }

        Method2Action act = Method2Action::Zero;
        const char* actName = xActionNameFromStego(m_records[i], m_stegoMode[i], &act);
        if (strcmp(actName, "invalid") == 0 || strcmp(actName, "unset") == 0)
        {
            invalidAct++;
            continue;
        }


        if (act == Method2Action::Zero)
        {
            achievedCost += m_records[i].rhoZero;
        }
        else if (act == Method2Action::Plus)
        {
            achievedCost += m_records[i].rhoPlus;
        }
        else if (act == Method2Action::Minus)
        {
            achievedCost += m_records[i].rhoMinus;
        }
    }

    const Double costRatio = (baselineCostActual > 0.0)
        ? (achievedCost / baselineCostActual) : 0.0;
    fprintf(stderr,
        "Analysis: baseline_actual=%.1f achieved=%.1f ratio=%.3f \n",
        baselineCostActual,
        achievedCost,
        costRatio);

    const size_t sampleN = m_stegoMode.size() < 10 ? m_stegoMode.size() : 10;
    fprintf(stderr, "PU mapping (sample, first %zu):\n", sampleN);
    for (size_t i = 0; i < sampleN; i++)
    {
        fprintf(stderr,
            "  i=%zu orig_mode=%d action=%s stego_mode=%d\n",
            i,
            m_records[i].mode,
            xActionNameFromStego(m_records[i], m_stegoMode[i], NULL),
            m_stegoMode[i]);
    }

    size_t wrapCount = 0;
    size_t planarDcTotal = 0;
    size_t planarDcMutated = 0;
    for (size_t i = 0; i < m_records.size(); i++)
    {
        const Int orig = m_records[i].mode;
        const Int stego = m_stegoMode[i];
        if (orig == PLANAR_IDX || orig == DC_IDX)
        {
            planarDcTotal++;
            if (stego >= 0 && stego != orig)
            {
                planarDcMutated++;
            }
        }
        if (stego < 0)
        {
            continue;
        }

        if ((orig == 2 && stego == 34) || (orig == 34 && stego == 2))
        {
            wrapCount++;
        }
    }

    fprintf(stderr,
        "PU mapping summary: total=%zu invalid_mode=%zu invalid_action=%zu wrap_2_34=%zu "
        "planardc_total=%zu planardc_mutated=%zu cover_vs_rec_mismatch=%zu pass1_key_overwrite=%zu\n",
        m_records.size(),
        invalidMode,
        invalidAct,
        wrapCount,
        planarDcTotal,
        planarDcMutated,
        m_diagCoverVsRecMismatch,
        m_diagPass1KeyOverwrite);
}


// Složí extrahovaná data do bajtù a uloží je do výstupního souboru, pokud je nastaven
Void Method2AIPM::flushExtractedData()
{
    if (m_outputFile.empty())
    {
        return;
    }

    FILE* fp = fopen(m_outputFile.c_str(), "wb");
    if (fp == NULL)
    {
        fprintf(stderr,
            "Method2AIPM: unable to open output file '%s' for extracted payload\n",
            m_outputFile.c_str());
        return;
    }

    if (!m_extractedBits.empty())
    {
		// Složí se bity do bajtù a zapíše se do souboru
        UInt byteVal = 0;
        UInt bitPos = 0;
        for (size_t i = 0; i < m_extractedBits.size(); i++)
        {
            byteVal = (byteVal << 1) | (m_extractedBits[i] & 1);
            bitPos++;
            if (bitPos == 8)
            {
                fputc(byteVal, fp);
                byteVal = 0;
                bitPos = 0;
            }
        }

        if (bitPos > 0)
        {
            byteVal <<= (8 - bitPos);
            fputc(byteVal, fp);
        }
        const size_t numBytes = (m_extractedBits.size() + 7) / 8;
        fprintf(stderr,
            "Method2AIPM: wrote %zu extracted bits (%zu bytes) to '%s'\n",
            m_extractedBits.size(), numBytes, m_outputFile.c_str());
    }
    else
    {
        fprintf(stderr,
            "Method2AIPM: wrote empty extracted payload to '%s' (cover IPM not recovered)\n",
            m_outputFile.c_str());
    }

    fclose(fp);
}

//! \}
