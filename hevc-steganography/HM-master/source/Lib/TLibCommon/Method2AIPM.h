/** \file     Method2AIPM.h
    \brief    Metoda 2A: vkládání do intra módù (IPM) pøes STCs

    První prùchod jen zapíše intra režim, který by kodér zvolil sám, a spoèítá, jak drahá je jeho zmìna
    Druhý prùchod snímek zakóduje znovu: dìlení blokù zùstane a režim nastaví STC
    Do SEI jdou délky zprávy po kanálech. Dekodér ète zprávu slepì z dekódovaných IPM
    
    
*/

#ifndef __METHOD2AIPM__
#define __METHOD2AIPM__

#include "DataHidingStrategy.h"
#include "Method2AIPM_SEI.h"
#include "stc_hm_api.h"

#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

class TComPic;
#include "TComDataCU.h"
#include "CommonDef.h"

//! \ingroup TLibCommon
//! \{

// Prùmìrné ceny z namìøeného testu
// Slouží jen k nastavení / vyvážení, aby tøi složky ceny (obraz, bity, sousedé) mìly podobnou váhu
static const Double METHOD2A_CALIB_AVG_RHO_S_PLUS = 2988.656;
static const Double METHOD2A_CALIB_AVG_RHO_S_MINUS = 11322.594;
static const Double METHOD2A_CALIB_AVG_RHO_R = 7.422;
static const Double METHOD2A_CALIB_AVG_RHO_Z = 7.0;
static const Int    METHOD2A_CALIB_QP_TYPICAL = 27;

// lambda = beta * omega * 2^((QP-12)/3.0)
// beta je 1
// omega je spoèítané tak, aby to vyšlo blízko prùmìrné ceny
// ypsilon stejnì srovná cenu sousedù s obrazovou cenou
static const Double METHOD2A_DEFAULT_BETA = 1.0;
static const Double METHOD2A_DEFAULT_OMEGA =
(METHOD2A_CALIB_AVG_RHO_S_PLUS + METHOD2A_CALIB_AVG_RHO_S_MINUS)
/ (2.0 * METHOD2A_CALIB_AVG_RHO_R * pow(2.0, ((Double)METHOD2A_CALIB_QP_TYPICAL - 12.0) / 3.0));
static const Double METHOD2A_DEFAULT_UPSILON =
(METHOD2A_CALIB_AVG_RHO_S_PLUS + METHOD2A_CALIB_AVG_RHO_S_MINUS)
/ (2.0 * METHOD2A_CALIB_AVG_RHO_Z);



enum class Method2Action : uint8_t
{
    Minus = 0,
    Zero = 1,
    Plus = 2
};


// Jeden intra blok po prvním prùchodu
// Kanál je 1, 2 nebo 3. Sousední bloky nesmí být ve stejném kanálu
struct IpmPuRecord
{
    TComDataCU* cu;       ///< CU, ve kterém tento predikèní blok leží
    UInt absPartIdx;      ///< Pozice bloku uvnitø CTU
    UInt puSize;          ///< Délka strany bloku v pixelech
    Int  mode;            ///< Intra režim z prvního prùchodu: -1 = ještì nevyplnìno
    Int  channel;         ///< Kanál 1, 2 nebo 3: 0 = blok nešlo oddìlit od sousedù
    Int  leftRef;         ///< Adresa levého souseda, nebo -1 když vlevo nic není
    Int  aboveRef;        ///< Adresa horního souseda, nebo -1 když nahoøe nic není
    Double rhoPlus;       ///< Cena posunu intra režimu o +1: vyšší èíslo je horší
    Double rhoZero;       ///< Cena, když intra režim zùstane beze zmìny
    Double rhoMinus;      ///< Cena posunu 
    UChar  depth;         ///< CU hloubka ve stromu CTU
    SChar  partSize;      ///< PartSize (SIZE_2Nx2N vs SIZE_NxN) pro jednoznaènou identifikaci PU
    Bool   candPlusValid; ///< True pokud existují platná data RDO pro +1
    Bool   candMinusValid;///< True pokud existují platná data RDO pro -1
};

// Tøi kanály proto, aby zmìna intra režimu na jednom bloku nerozbila predikci souseda
class Method2AIPM : public DataHidingStrategy
{
public:
    Method2AIPM();
    virtual ~Method2AIPM();

    // ID metody, vkládání, extrakce
    virtual Int  getMethodId() const;
    virtual Void embedData(DataHidingEmbedContext& context);
    virtual Void extractData(DataHidingExtractContext& context);

    virtual Bool onIntraModeEvaluated(TComDataCU* cu, UInt absPartIdx, UInt partIdx, UInt origMode, UInt& forcedMode);
    virtual Void onCandidateModeCost(TComDataCU* cu, UInt absPartIdx, UInt candidateMode, Distortion distY, UInt bitsTotal);
    virtual Void onBeginIntraFrame(TComPic* pcPic);
    virtual Void onBeginEmbedding(TComPic* pcPic);

    // Zaèátek druhého prùchodu  a akce po druhém prùchodu
    virtual Void onBeforeTwoPassRedo(TComPic* pcPic);
    virtual Void onAfterTwoPassRedo(TComPic* pcPic);

    // Druhý prùchod je nutný. Bez nìj by se poèítalo jiné dìlení blokù, než se pak zapíše
    virtual Bool requiresIntraFrameTwoPass() const;
    virtual Bool isPass2EmbeddingActive() const;
    virtual Bool isPass2PartitionLocked() const;

    // Zámek z prvního prùchodu. Druhý prùchod nesmí blok rozdìlit jinak, pak totiž pùvodní a nové bloky nesedí
    virtual Bool queryLockedCuSplit(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, Bool bBoundary, Bool& rShouldSplit) const;
    virtual Bool queryLockedPartSize(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, PartSize trialSize, Bool& rAllow) const;
    virtual Void processPicture(TComPic* pcPic, Bool isEncoder);

    // nastavení souboru se zprávou + soubor kam se zpráva zapíše
    Void configure(const std::string& payloadFile, const std::string& outputFile);
    // Kolik intra snímkù se oèekává
    Void setPlannedIntraFrames(UInt numFrames);
    // Na konci kódování vypíše, kolik bitù zprávy se skuteènì vložilo 
    Void onEncodeSessionEnd();
    // Zapne pøepis režimù
    virtual Void enablePass2Embed();
    // Uloží dìlení blokù z hotového intra snímku
    Void snapPartitionFromPicture(TComPic* pcPic);
    // Stejný lock dìlení, volaný z kodéru pøed druhým prùchodem
    virtual Void snapPartitionLockFromPicture(TComPic* pcPic);
    // Spoèítá bloky pro diagnostiku a pak vrátí pùvodní záznamy
    Void logFinalizePuCount(TComPic* pcPic, const char* label);
    // Jenom ladìní - výpis
    virtual Void logEmbeddingDiagnostics(TComPic* pcPic, const char* label);
    // Pøedá kodéru doplòkovou SEI s délkami payloadu
    SEIUserDataUnregistered* takeCoverIPM_SEI();
    // Zapíše pøeètená data do výstupního souboru
    Void flushExtractedData();

private:
    std::vector<IpmPuRecord> m_records; // Seznam intra blokù aktuálního snímku
    std::map<UInt, Int>      m_absPartIdxToRecordIdx;   // Adresa bloku -> poøadí v m_records
    std::map<UInt64, Int>    m_pass1IPMByKey;   // Pùvodní intra režim z prvního prùchodu
    std::vector<UInt>        m_channelMembers[4];   // Index 0 jsou nezaøazené bloky, indexy 1..3 jsou tøi kanály
    std::vector<Double>      m_rhoZ;    // Cena sousedù
    std::vector<Int>         m_stegoMode;   // Intra režim, který pro blok vybralo STC. -1 znamená, že ještì není
    std::vector<int>         m_payloadBits; // Bity tajné zprávy
    std::vector<int>         m_extractedBits;   // Extrahované bity
    std::size_t              m_payloadOffset;       // Kolik bitù zprávy už bylo vloženo
    std::size_t              m_lastFramePayloadStart;   // Offset zprávy na zaèátku aktuálního snímku
    Int                      m_embeddingPoc;    // Èíslo snímku, kde se právì vkládá
    std::size_t              m_originalPayloadBitCount; // Délka zprávy pøed pøípadným oøíznutím
    std::size_t              m_totalCapacityBits;   // Kolik bitù se do naplánovaných snímkù vejde
    UInt                     m_capacityFramesSeen;  // Kolik intra snímkù už pøispìlo ke kapacitì
    UInt                     m_plannedIntraFrames;  // Kolik intra snímkù kodér èeká
    Bool                     m_capacityTruncationApplied;  // True, když se zpráva musela zkrátit, protože se nevešla
    std::map<std::pair<UInt64, Int>, std::pair<Distortion, UInt> > m_candCache;   // Pro adresu bloku a režim uloží chybu predikce a poèet bitù
    size_t                   m_diagPass1KeyOverwrite;
    size_t                   m_diagCoverVsRecMismatch;
    Double                   m_beta;    // Váha 1
    Double                   m_omega;   // Váha, která srovná bity režimu s chybou obrazu
    Double                   m_upsilon; // Váha, která srovná cenu sousedù s chybou obrazu
    UInt                     m_stcHeight;   // Výška STC
    std::string              m_payloadFile; // Odkud se ète tajná zpráva
    std::string              m_outputFile;  // Kam dekoder zapíše pøeètenou zprávu
    UInt64                   m_aggChannelPu[4]; // Diagnostika - souèet blokù v kanálech pøes snímky
    UInt                     m_aggFrameCount;       // Kolik snímkù už diagnostika vidìla
    Bool                     m_pass2Active; // True bìhem druhého prùchodu
    Bool                     m_pass2EmbedActive;    // True, když se ve druhém prùchodu už pøepisují režimy
    Bool                     m_hasCoverSei;         // True, dokud koder nevyzvedne SEI s délkami
    CoverIPM_SEI             m_coverSei;        // Pøipravená doplòková zpráva pro aktuální snímek
    uint32_t                 m_payloadBitsPerCh[3];         // Kolik bitù zprávy šlo do kanálù 1, 2 a 3
    uint32_t                 m_layerBitsPerCh[3][2];        // Rozdìlení bitù do dvou vrstev STC 


    // Zámek - slouží k zafixování - uzamèení- stromu dìlení bloku HEVC mezi prnvím a druhým prùchodem
    struct PartitionLockEntry
    {
        UChar depth;    // Hloubka uzlu ve stromu CU, jak vyšla v prvním prùchodu
        SChar partSize; // Velikost èásti, jak vyšla v prvním prùchodu
    };

    std::map<UInt64, PartitionLockEntry> m_partitionLock;
    Bool    m_partitionLockValid;

    // Zapíše jeden uzel stromu a jde do potomkù
    Void xSnapPartitionRec(TComDataCU* cu, UInt absPartIdx, UInt depth);
    // Naète bity zprávy ze souboru
    Void xLoadPayloadBits();
    // Nejvìtší délka zprávy
    static std::size_t xMaxStcPayloadForCover(std::size_t coverN, uint32_t height);
    // Souèet kapacity tøí kanálù v aktuálním snímku
    std::size_t xComputeFrameCapacity() const;
    // Pøiète kapacitu snímku - > když se zpráva nevejde, konec se oøízne
    Void xAccumulateCapacityAndTruncate(Int poc);
    // Vypíše kanály a ceny po vložení - diagnostika
    Void xLogPostEmbedDiagnostics();
    // Diagnostika
    static const char* xActionNameFromStego(const IpmPuRecord& rec, Int stegoMode, Method2Action* outAct);
    // True, když je intra režim v platném rozsahu (0..34)
    static Bool xIsValidIpm(Int mode);
    // Cover režim z 1. prùchodu, jinak režim uložený v záznamu
    Int  xCoverMode(const IpmPuRecord& rec) const;
    // Sestaví trojici cen: poøadí -1, 0, +1
    Void xFillPm1Costs(const IpmPuRecord& rec, float costs3[3]) const;
    static Void xComputeChannelEntropyBounds(const std::vector<float>& costs_k, std::size_t coverN,
        std::size_t& outNwet, std::size_t& outN1, std::size_t& outN2, std::size_t& outNzero, Double& outHmax);
    // Každý kanál má vlastní STC nad svými bloky
    Void xRunSTCPerChannel();
    // Do SEI jdou jen délky zprávy a délka 2. LSB vrstvy
    Void xStorePayloadMetaToSEI();
    // Dekodér ète bity z dekódovaných režimù. Délky vrstev bere ze SEI
    Void xExtractPayloadViaSTC(TComPic* pcPic);
    // Jedno volání ml_extract pro jeden kanál
    std::vector<int> xExtractChannelBits(const std::vector<UInt>& members, const uint32_t layerBits[2]) const;
    // Adresa bloku v celém snímku
    UInt xGlobalPartKey(const TComDataCU* cu, UInt absPartIdx) const;
    static UInt64 xPackPuGeomKey(UInt globalPartIdx, UChar depth, SChar partSize);
    UInt64 xPuGeomKey(const TComDataCU* cu, UInt absPartIdx) const;
    static UInt64 xLockKey(UInt globalPartIdx, UInt depth);
    // Najde záznam bloku 
    Int  xFindRecordIdxForPart(const TComDataCU* cu, UInt partIdxCuRelative) const;
    // Zapíše adresu levého a horního intra souseda. Když soused není, zùstane -1
    Void xFillNeighborRefs(TComDataCU* cu, UInt absPartIdx, Int& leftRef, Int& aboveRef) const;
    // Založí nebo pøepíše záznam bloku
    Void xUpsertPuRecord(TComDataCU* cu, UInt absPartIdx, Int mode);
    // Z hotového snímku znovu sesbírá bloky, aby poøadí sedìlo s tím, co se zakóduje
    Void xFinalizeRecordsFromPicture(TComPic* pcPic);

    // Projde strom CTU a v listech zapíše predikèní bloky
    Void xCollectCtuPUs(TComDataCU* pcCU, UInt absPartIdx, UInt depth);
    Void xCollectLeafCuPUs(TComDataCU* pcCU, UInt absPartIdx, UInt depth);

    // Rozdìlí bloky do kanálù  tak, aby levý ani horní soused nebyli spolu
    Void xConstructIsolatedChannels();
    // Spoèítá cenu sousedù
    Void xComputeInterPUDistortion();
    // Spoèítá cenu +1, 0 a -1 pro každý blok
    Void xComputeIntraPUDistortion();
    // Kolik bitù stojí zápis režimu
    UInt xRmode(Int mode, TComDataCU* cu, UInt absPartIdx) const;
    // Režimy
    static Int xAngularModePlus(Int mode);
    static Int xAngularModeMinus(Int mode);
    // Výpoèty lambda atd.
    static Double xLambdaForQp(Int qp, Double beta, Double omega);
    static Void xLogLambdaCalibrationTable(Double beta, Double omega);
    // Vrátí uloženou chybu a bity. Když v pamìti nejsou, vrátí false
    Bool xLookupCandCache(UInt64 puKey, Int mode, Distortion& dist, UInt& bits) const;
};

//! \}

#endif // __METHOD2AIPM__
