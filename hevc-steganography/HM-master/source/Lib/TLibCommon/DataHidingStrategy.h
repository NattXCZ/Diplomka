/** \file     DataHidingStrategy.h
    \brief    Rozhraní strategie pro skrývání dat
 */

#ifndef __DATAHIDINGSTRATEGY__
#define __DATAHIDINGSTRATEGY__

#include "CommonDef.h"
#include "TComMotionInfo.h"
#include <string>

class TComDataCU;
class TComPic;
class TComTU;

//! \ingroup TLibCommon
//! \{

/// Identifikátory metod skrývání dat
/// Tyto hodnoty se pøedávají v pøíkazovém øádku pomocí volby"-dh"

static const Int DATA_HIDING_METHOD_DISABLED = 0;   // Skrývání dat vypnuto
static const Int DATA_HIDING_METHOD_1DCT_DST = 1;   // DCT\DST metoda (1A)
static const Int DATA_HIDING_METHOD_2A_IPM = 2;     // Metoda IPM (2A)
static const Int DATA_HIDING_METHOD_3A_SAMVP = 3;   // Metoda A-SAMVP (3C)
static const Int DATA_HIDING_METHOD_MAX = 4;

/// Každá metoda využívá vlastní rozšíøení
struct DataHidingEmbedContext
{
    TComDataCU* cu;       ///< vždy k dispozici
    TComPic* pic;      ///< vždy k dispozici

    // Data specifická pro TU (transform unit)
    TComTU* tu;       ///< nullptr - pokud se nejedná o úroveò TU
    ComponentID compID;
    TCoeff* quantCoeffs; ///< nullptr - pokud se nejdná o úroveò TU
    UInt        numCoeff;
    UInt        tuWidth;
    UInt        tuHeight;
    Bool        useDST;
    Int         qp;

    // Rozšíøení specifické pro danou metodu — každá metoda pøidává vlastní potøebné vìci
    void* methodData; ///<  ukazatel na data specifická pro metodu

    DataHidingEmbedContext()
        : cu(nullptr), pic(nullptr), tu(nullptr)
        , compID(COMPONENT_Y), quantCoeffs(nullptr)
        , numCoeff(0), tuWidth(0), tuHeight(0)
        , useDST(false), qp(0), methodData(nullptr)
    {
    }
};

struct DataHidingExtractContext
{
    TComDataCU* cu;
    TComPic* pic;
    TComTU* tu;       ///< nullptr pokud není TU-level
    ComponentID compID;
    TCoeff* quantCoeffs;
    UInt        numCoeff;
    UInt        tuWidth;
    UInt        tuHeight;
    Bool        useDST;
    Int         qp;
    void* methodData;

    DataHidingExtractContext()
        : cu(nullptr), pic(nullptr), tu(nullptr)
        , compID(COMPONENT_Y), quantCoeffs(nullptr)
        , numCoeff(0), tuWidth(0), tuHeight(0)
        , useDST(false), qp(0), methodData(nullptr)
    {
    }
};

// ====================================================================================================================
// Definice tøídy
// ====================================================================================================================

/// Tøída pro algoritmy skrývání dat
class DataHidingStrategy
{
public:

    // destruktor
    virtual ~DataHidingStrategy() {}

    // ID metody
    virtual Int  getMethodId() const = 0;

    // vkládání dat
    virtual Void embedData(DataHidingEmbedContext& ctx) { (void)ctx; }

    // extrakce
    virtual Void extractData(DataHidingExtractContext& ctx) { (void)ctx; }

    // zda byl rozhodnut intra mod
    // pro logiku metod, které reagují až na výsledný intra mod
    virtual Void onIntraModeDecided(TComDataCU* cu, UInt absPartIdx, UInt depth, Bool isEncoder)
    {
        (void)cu; (void)absPartIdx; (void)depth; (void)isEncoder;
    }

    // zda byl rozhodnut  pohybový vektor (inter)
    virtual Void onMotionVectorDecided(TComDataCU* cu, UInt absPartIdx, Bool isEncoder)
    {
        (void)cu; (void)absPartIdx; (void)isEncoder;
    }

    // zda bylo rozhodnuto dìlení - partiton bloku
    virtual Void onTBPartitionDecided(TComDataCU* cu, TComTU& rTu, Bool isEncoder)
    {
        (void)cu; (void)rTu; (void)isEncoder;
    }


    // true, pokud metoda vynutila jiný mód (forcedMode), jinak false
    virtual Bool onIntraModeEvaluated(TComDataCU* cu, UInt absPartIdx, UInt partIdx, UInt origMode, UInt& forcedMode)
    {
        (void)cu; (void)absPartIdx; (void)partIdx; (void)origMode;
        (void)forcedMode; return false;
    }

    // poskytne metodì RD statistiky kandidáta (distortion + bits) 
    // u 2A se používá pro výpoèet cen vkládání
    virtual Void onCandidateModeCost(TComDataCU* cu, UInt absPartIdx, UInt candidateMode, Distortion distY, UInt bitsTotal)
    {
        (void)cu; (void)absPartIdx; (void)candidateMode; (void)distY; (void)bitsTotal;
    }

    // zaèátek zpracování intra snímku
    virtual Void onBeginIntraFrame(TComPic* pcPic) { (void)pcPic; }

    // zaèátek samotné embedding fáze
    virtual Void onBeginEmbedding(TComPic* pcPic) { (void)pcPic; }

    // pøed opakováním 2. prùchodu
    virtual Void onBeforeTwoPassRedo(TComPic* pcPic) { (void)pcPic; }

    // po 2. prùchodu
    virtual Void onAfterTwoPassRedo(TComPic* pcPic) { (void)pcPic; }

    // indikuje potøebu intra-frame two-pass režimu (typicky metoda 2A)
    virtual Bool requiresIntraFrameTwoPass() const { return false; }

    // indikuje potøebu GOP-level two-pass režimu (typicky metoda 3C)
    virtual Bool requiresGopTwoPass() const { return false; }

    // když je true, Acess Unit write se odloží
    virtual Bool shouldDeferAccessUnitWrite() const { return false; }

    // konec pass-1 pro jeden frame v GOP
    virtual Void onGopPass1FrameEnd(TComPic* pcPic, UInt gopId) { (void)pcPic; (void)gopId; }

    // konec pass-1 pro celý GOP
    virtual Void onGopPass1Complete(UInt gopSize) { (void)gopSize; }

    // aktivuje pass-2 embedding
    virtual Void enablePass2Embed() {}

    // vytvoøí snapshot partition z pass-1 pro deterministický výpoèet v pass-2
    virtual Void snapPartitionLockFromPicture(TComPic* pcPic) { (void)pcPic; }

    // diagnostika
    virtual Void logEmbeddingDiagnostics(TComPic* pcPic, const char* label)
    {
        (void)pcPic; (void)label;
    }

    // true, pokud je aktivní pass-2 embedding
    virtual Bool isPass2EmbeddingActive() const { return false; }

    // true, pokud je aktivní lock partition
    virtual Bool isPass2PartitionLocked() const { return false; }

    // true, pokud metoda poskytla platný zámek v rShouldSplit
    virtual Bool queryLockedCuSplit(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, Bool bBoundary, Bool& rShouldSplit) const
    {
        (void)cu; (void)absPartIdx; (void)uiDepth; (void)bBoundary; (void)rShouldSplit;
        return false;
    }

    // true - metoda urèila, zda trialSize povolit
    virtual Bool queryLockedPartSize(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, PartSize trialSize, Bool& rAllow) const
    {
        (void)cu; (void)absPartIdx; (void)uiDepth; (void)trialSize; (void)rAllow;
        return false;
    }
 
    // dotaz na lock inter trial (merge vs non-merge) v pass-2
    // pokud vyžaduje merge, metoda vrátí i merge index
    virtual Bool queryLockedInterPredTrial(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, Bool trialIsMerge, Bool& rAllow, UInt& rLockedMergeIndex) const
    {
        (void)cu; (void)absPartIdx; (void)uiDepth; (void)trialIsMerge; (void)rAllow; (void)rLockedMergeIndex;
        return false;
    }


    // vrací zamknuté inter parametry PU (rMergeFlag/rMergeIndex, rinterDir, MV/MVD/MVP),
    // aby pass-2 mohl pøeskoèit ME/RDO a pøesnì opakovat pass-1
    virtual Bool queryLockedInterPu(const TComDataCU* cu, UInt absPartIdx, UInt partIdx, Bool& rMergeFlag, UInt& rMergeIndex, UInt& rInterDir,
        TComMvField rMvField[NUM_REF_PIC_LIST_01], Int rMvpIdx[NUM_REF_PIC_LIST_01], Int rMvpNum[NUM_REF_PIC_LIST_01], TComMv rMvd[NUM_REF_PIC_LIST_01]) const
    {
        (void)cu; (void)absPartIdx; (void)partIdx;
        (void)rMergeFlag; (void)rMergeIndex; (void)rInterDir;
        (void)rMvField; (void)rMvpIdx; (void)rMvpNum; (void)rMvd;
        return false;
    }

    // vrací zamknutý intra stav PU (rPartSize, rPredMode, rDepth, rIntraDirLuma/rIntraDirChroma) pro deterministický pass-2
    virtual Bool queryLockedIntraPu(const TComDataCU* cu, UInt absPartIdx,
        UInt& rPartSize, UInt& rPredMode, UInt& rDepth, UInt& rIntraDirLuma, UInt& rIntraDirChroma) const
    {
        (void)cu; (void)absPartIdx;
        (void)rPartSize; (void)rPredMode; (void)rDepth;
        (void)rIntraDirLuma; (void)rIntraDirChroma;
        return false;
    }

    // frame-level po dokonèení snímku
    virtual Void processPicture(TComPic* pcPic, Bool isEncoder) { (void)pcPic; (void)isEncoder; }

    // pøedá cesty na vstup / extrahovaný výstup
    virtual Void configure(const std::string& payloadFile, const std::string& outputFile)
    {
        (void)payloadFile; (void)outputFile;
    }

    // finalizace extrakce
    virtual Void flushExtractedData() {}
};

/// Null strategy - vypnutý režim skrývání dat
class NullDataHidingStrategy : public DataHidingStrategy
{
public:
    // vrací ID pro vypnuté vkládání dat (-dh 0)
    virtual Int  getMethodId() const { return DATA_HIDING_METHOD_DISABLED; }

    // prázdná implementace vkládání
    virtual Void embedData(DataHidingEmbedContext&) {}

    // prázdná implementace extrakce
    virtual Void extractData(DataHidingExtractContext&) {}

    // žádné dodateèné zpracování snímku
    virtual Void processPicture(TComPic*, Bool) {}
};

//! \}

#endif // __DATAHIDINGSTRATEGY__
