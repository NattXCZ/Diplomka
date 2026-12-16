/** \file     Method3ASAMVP.h
    \brief    Metoda 3: zpráva se schová do indexu AMVP kandidáta

*/

#ifndef __METHOD3ASAMVP__
#define __METHOD3ASAMVP__

#include "DataHidingStrategy.h"
#include "Method3ASAMVP_SEI.h"
#include "stc_hm_api.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

class TComPic;
class TComPicYuv;
#include "TComDataCU.h"
#include "TComMv.h"
#include "TComSlice.h"
#include "CommonDef.h"

//! \ingroup TLibCommon
//! \{

// Prvních 32 bitù zprávy je její délka v bajtech
// Dekodér podle toho pozná, kde tajná zpráva konèí
static const UInt M3_PAYLOAD_SIZE_HEADER_BITS = 32;

// Jedno místo, kam jde vložit bit (bit je parita indexu kandidáta (0 nebo 1))
struct SamvpSlotRecord
{
    TComDataCU* cu;             ///< CU, ve kterém slot leží
    UInt        absPartIdx;     ///< Pozice predikèního bloku uvnitø CTU
    UInt        treeAbsPartIdx; ///< Pozice koøene stromu
    UInt        partIdx;        ///< Poøadí èásti uvnitø CU
    RefPicList  refList;        ///< Seznam referenèních snímkù, L0 nebo L1
    Int         coverIdx;       ///< Index kandidáta z prvního prùchodu, pøed vložením zprávy
    Int         stegoIdx;       ///< Index po vložení
    TComMv      mvFinal;        ///< Výsledný pohybový vektor bloku
    TComMv      mvCand[2];      ///< Dva AMVP kandidáti - jejich prohození nese jeden bit
    TComMv      mvdCover;       ///< Rozdíl vektoru vùèi pùvodnímu kandidátovi
    UInt        mvpNum;         ///< Poèet kandidátù - slot vznikne jen když jsou dva
    Double      rhoFlip;        ///< Cena prohození indexu, v bitech - ponechání stojí 0
    uint64_t    globalKey;      ///< Adresa slotu - podle ní se sloty øadí na kodéru i dekodéru

};

// Snímek z prvního prùchodu, který se ve druhém zakóduje znovu
// sliceBackup je kopie
struct Method3GopFrameRedo
{
    TComPic* pic;             ///< Snímek, který se má znovu zakódovat
    TComPicYuv* picYuvRecOut; ///< Kam se zapíše rekonstruovaný obraz
    TComSlice   sliceBackup;  ///< Kopie slice z prvního prùchodu
    UInt        gopId;        ///< Èíslo GOP, do kterého snímek patøí
    Int         poc;          ///< Poøadí snímku v zobrazení
    Int         sliceQP;      ///< QP slice z prvního prùchodu
    Double      lambda;       ///< Lambda z prvního prùchodu, aby druhé kódování bylo stejné
    Bool        pendingPass2; ///< True, dokud druhý prùchod tento snímek ještì nezpracoval

};

// Dva prùchody pøes GOP. Zpráva se nepoèítá, dokud nejsou sloty ze všech snímkù GOP
class Method3ASAMVP : public DataHidingStrategy
{
public:
    Method3ASAMVP();
    virtual ~Method3ASAMVP();

    // Èíslo metody, konfigurace a zapsání zprávy
    virtual Int  getMethodId() const;
    virtual Void configure(const std::string& payloadFile, const std::string& outputFile);
    virtual Void flushExtractedData();

    // Pøedá kodéru SEI se seznamem adres
    SEIUserDataUnregistered* takeGopSlotsSEI();

    // Po volbì pohybového vektoru
    virtual Void onMotionVectorDecided(TComDataCU* cu, UInt absPartIdx, Bool isEncoder);
    virtual Void onBeginEmbedding(TComPic* pcPic);
    // Dekoder skládá sloty a po posledním snímku GOP zprávu vytáhne
    virtual Void processPicture(TComPic* pcPic, Bool isEncoder);

    // STC potøebuje všechny sloty GOP najednou. Proto se snímek z prvního prùchodu ještì nezapisuje
    virtual Bool requiresGopTwoPass() const;
    // První prùchod se ještì nezapisuje -  zapíše se až po druhém prùchodu
    virtual Bool shouldDeferAccessUnitWrite() const;
    // Konec snímku v prvním prùchodu
    virtual Void onGopPass1FrameEnd(TComPic* pcPic, UInt gopId);
    // GOP je sesbíraný
    virtual Void onGopPass1Complete(UInt gopSize);
    // Zapne druhý prùchod - ve kterém se pøepisují indexy kandidátù
    virtual Void enablePass2Embed();
    // Uloží dìlení blokù, merge, AMVP i intra režimy z prvního prùchodu
    virtual Void snapPartitionLockFromPicture(TComPic* pcPic);
    // Diagnostika
    virtual Void logEmbeddingDiagnostics(TComPic* pcPic, const char* label);
    // True, když druhý prùchod pøepisuje rozhodnutí z prvního
    virtual Bool isPass2EmbeddingActive() const;
    // True, když druhý prùchod musí držet dìlení blokù z lock
    virtual Bool isPass2PartitionLocked() const;
    // True po celou dobu druhého prùchodu
    Bool isPass2Active() const;
    
    // Druhý prùchod se ptá, jestli se má CU rozdìlit
    virtual Bool queryLockedCuSplit(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, Bool bBoundary, Bool& rShouldSplit) const;
    
    // Povolí jen velikost èásti uloženou v prvním prùchodu
    virtual Bool queryLockedPartSize(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, PartSize trialSize, Bool& rAllow) const;
    
    // Povolí merge, nebo AMVP, podle toho, co vyšlo v prvním prùchodu
    virtual Bool queryLockedInterPredTrial(const TComDataCU* cu, UInt absPartIdx, UInt uiDepth, Bool trialIsMerge, Bool& rAllow, UInt& rLockedMergeIndex) const;
    
    // Vrátí celý inter blok z lock: merge, index, vektory i MVD
    virtual Bool queryLockedInterPu(const TComDataCU* cu, UInt absPartIdx, UInt partIdx, Bool& rMergeFlag, UInt& rMergeIndex, UInt& rInterDir,
        TComMvField rMvField[NUM_REF_PIC_LIST_01], Int rMvpIdx[NUM_REF_PIC_LIST_01], Int rMvpNum[NUM_REF_PIC_LIST_01], TComMv rMvd[NUM_REF_PIC_LIST_01]) const;
    
    // Vrátí intra blok z lock, vèetnì režimu jasu a barvy
    virtual Bool queryLockedIntraPu(const TComDataCU* cu, UInt absPartIdx,
        UInt& rPartSize, UInt& rPredMode, UInt& rDepth, UInt& rIntraDirLuma, UInt& rIntraDirChroma) const;
    
    // Ve druhém prùchodu pøepíše intra režim na hodnotu z lock, aby se strom nelišil
    virtual Bool onIntraModeEvaluated(TComDataCU* cu, UInt absPartIdx, UInt partIdx, UInt origMode, UInt& forcedMode);

    // Zapíše zamèené režimy pøímo do snímku pøed druhým kódováním
    Void applyIntraPuLockToPicture(TComPic* pcPic);
    Void applyInterPuLockToPicture(TComPic* pcPic);

    // Uloží snímek pøed druhým prùchodem
    Void storeGopFrameRedo(TComPic* pcPic, TComPicYuv* picYuvRecOut, UInt gopId, const TComSlice& sliceBackup, Int sliceQP, Double lambda);
    // Seznam snímkù, které se mají zakódovat znovu
    const std::vector<Method3GopFrameRedo>& getGopFrameRedoList() const;
    // True, když tenhle snímek ještì èeká na druhý prùchod
    Bool isFramePendingForPass2(const TComPic* pcPic) const;
    // Oznaèí snímek jako hotový, aby se nezakódoval ještì jednou
    Void markGopFrameRedoProcessed(const TComPic* pcPic);
    // Poèet snímkù jednoho GOP
    Void setGopSize(UInt gopSize);
    // Zaèátek nového GOP
    Void beginGopPass1Collection(UInt gopSize);
    // True, když už dorazily všechny snímky GOP a smí se spoèítat STC
    Bool isGopPass1ReadyForEmbedding() const;
    // Konec videa uprostøed GOP. Snímky se dopíšou bez vkládání, STC se nespustí
    Void onEncoderFlushIncompleteGop();
    // Druhý prùchod celé skupiny skonèil. Stav GOP se vynuluje pro další skupinu
    Void onGopPass2BatchComplete();

private:
    struct PartitionLockEntry
    {
        // Hloubka, velikost èásti a pøíznak pøeskoèení, jak vyšly v prvním prùchodu
        UChar depth;
        SChar partSize;
        Bool  skipFlag;
    };

    struct InterPuLockEntry
    {
        // Hloubka inter bloku z lock
        UChar        depth;
        Bool         mergeFlag;
        UInt         mergeIndex;
        UInt         interDir;
        TComMvField  mvField[NUM_REF_PIC_LIST_01];
        TComMv       mvd[NUM_REF_PIC_LIST_01];
        Int          mvpIdx[NUM_REF_PIC_LIST_01];
        Int          mvpNum[NUM_REF_PIC_LIST_01];
    };

    struct IntraPuLockEntry
    {
        // Hloubka, velikost a režim intra bloku ze zámku
        UChar depth;
        SChar partSize;
        SChar predMode;
        UChar intraDirLuma;
        UChar intraDirChroma;
        Bool  isIntra;
    };

    std::vector<SamvpSlotRecord>   m_gopSlots;              // Místa v celém GOP kam lze vložit jeden bit
    std::vector<Method3GopFrameRedo> m_gopFrameRedo;        // Snímky èekající na druhé zakodovaní
    std::vector<int>               m_payloadBits;           // Bity zprávy i s hlavièkou
    std::vector<int>               m_extractedBits;         // Bity extrahované zprávy
    std::size_t                    m_payloadOffset;         // Kolik bitù zprávy už bylo vloženo
    UInt                           m_payloadSizeBytes;      // Délka zprávy - bez hlavièky
    UInt                           m_originalPayloadByteCount;  // Délka zprávy v bajtech, jak se naèetla ze souboru
    Bool                           m_payloadSizeBytesKnown; // True pokud pøeèetl délku z tìch 32 bitù
    UInt                           m_gopSize;               // Poèet snímkù v jednom GOP 
    UInt                           m_framesInGop;           // Kolik snímkù z aktuálního GOP dekoder už vidìl
    Bool                           m_pass2Active;           // True bìhem druhého prùchodu
    Bool                           m_pass2EmbedActive;      // True, když se ve druhém prùchodu pøepisují indexy a locks
    Bool                           m_gopPass1Collecting;    // True dokud se sbírají snímky aktuálního GOP
    Bool                           m_partitionLockValid;    // Lock naplnìný
    Bool                           m_interLockValid;        // Inter lock naplnìný
    Bool                           m_intraLockValid;        // Intra lock naplnìný
    Double                         m_alpha;                 // Cílová èást kapacity
    UInt                           m_stcHeight;             // Výška trellis
    std::map<uint64_t, Int>            m_keyToSlotIdx;      // Adresa slotu kvùli poøadí
    std::map<uint64_t, PartitionLockEntry> m_partitionLock; // Lock dìlení
    std::map<uint64_t, InterPuLockEntry>   m_interPuLock;   // Lock intra bloku
    std::map<uint64_t, IntraPuLockEntry>   m_intraPuLock;   // Lock inter bloku
    std::map<uint64_t, Bool>               m_pass2SlotKeysHit;  // Ktere sloty druhý pruchod vidìl
    SamvpGopSlots_SEI              m_gopSlotsSei;           // Pøipravená SEI zpráva s adresami slotù a délkou zprávy
    Bool                           m_hasGopSlotsSei;        // True, dokud kodér SEI nevyzvedne
    Bool                           m_decoderCollectSlots;   // True, když dekodér má sloty skládat
    std::map<uint64_t, SamvpSlotRecord> m_decoderSlotLookup;    // Sloty, které dekodér našel ve snímcích, podle adresy
    std::vector<uint64_t>          m_decoderGopSeiKeys;     // Adresy z SEI, v poøadí kodéru
    UInt                           m_lastEmbeddedPayloadBits;       // Kolik bitù se vložilo do právì zpracovaného GOP
    UInt                           m_decoderGopSeiPayloadBits;  // Délka zprávy pro tento GOP
    std::string                    m_payloadFile;           // Místo s tajnou zprávou
    std::string                    m_outputFile;            // Kam se zapíše extrahovaná zpráva

    // Cena prohození dvou kandidátù
    Double xComputeRho(const TComMv& mv0, const TComMv& mv1, const TComMv& mvFinal) const;
    // Odhad bitù jednoho pohybového rozdílu
    UInt   xBitsOfMvd(const TComMv& mvd) const;
    // Adresa slotu 
    uint64_t xGlobalSlotKey(const TComDataCU* cu, UInt absPartIdx, RefPicList refList) const;
    // Adresa bloku v celém videu - èíslo frame a pozice v CTU
    uint64_t xGlobalPuKey(const TComDataCU* cu, UInt absPartIdx) const;
    // Smaže sloty a locks, velikost GOP zùstane
    Void   xResetGopState(Bool preserveGopSize = false);
    // Naète zprávu
    Void   xLoadPayloadBits();
    // Pøidá na zaèátek zprávy její délku (hlavièka)
    Void   xPrependPayloadSizeHeader(UInt payloadSizeBytes);
    // Dekoder pøeèetl 32 bitù z hlavièky a zjistí z nich tu délku zprávy
    Bool   xTryParsePayloadSizeHeader();
    // Zkrátí délku tak, aby se vešla do zbývajících bitù i do poètu slotù
    std::size_t xShrinkStcPayloadToFit(std::size_t l, std::size_t remaining, std::size_t n) const;
    // Kolik bitù má celá zpráva vèetnì pøidané 32bitové délky
    std::size_t xStreamTotalBitCount() const;
    // Jedno STC na sloty celého GOP, seøazené podle adresy
    Bool   xRunEmbeddingForGop();
    // Nejvìtší délka, kterou lze do daného poètu slotù vložit
    static std::size_t xMaxStcPayloadForCover(std::size_t coverN, uint32_t height);
    // Zpráva se ète pøímo z indexù po vložení, ne jako rozdíl pùvodního indexu
    Void   xRunExtractionForGop();
    // Pøipraví SEI - délku vložených bitù a adresy slotù
    Void   xStoreGopSlotsToSei();
    // Dekodér hledá ve snímku SEI
    Void   xTryLoadGopSlotsSeiFromPicture(TComPic* pcPic);
    // Složí sloty v poøadí adres z SEI
    Bool   xBuildDecoderGopSlotsFromSei();
    // Když má blok dva AMVP kandidáty, pøidá ho jako slot
    Void   xCollectAmvpSlotForRefList(TComDataCU* cu, UInt absPartIdx, RefPicList refList, Bool isEncoder);
    // Zapíše do bloku index, který vybralo STC
    Void   xApplyStegoIdxToCu(TComDataCU* cu, UInt absPartIdx, RefPicList refList, const SamvpSlotRecord& rec);
    // Z hotového snímku z prvního prùchodu uloží locks a sloty
    Void   xFinalizePass1FrameFromFinalPicture(TComPic* pcPic);

private:
    // Projde hotový strom a uloží dìlení, intra a inter bloky
    Void   xWalkFinalCuTreeRec(TComDataCU* cu, UInt absPartIdx, UInt depth);
    // Projde strom a na listech hledá AMVP sloty
    Void   xWalkCuTreeForAmvpSlots(TComDataCU* cu, UInt absPartIdx, UInt depth, Bool requireAmvpCand);
    // Projde všechny CTU snímku a sbírá sloty
    Void   xEnumerateAmvpSlotsFromPicture(TComPic* pcPic, Bool requireAmvpCand);
    // V listu uloží každou inter èást do lock
    Void   xSnapInterPuPartsAtLeaf(TComDataCU* cu, UInt treeAbsPartIdx);
    // V listu hledá èásti, které mají dva AMVP kandidáty
    Void   xEnumerateAmvpSlotsAtLeaf(TComDataCU* cu, UInt treeAbsPartIdx, Bool requireAmvpCand);
    // Z jedné èásti a jednoho seznamu referencí udìlá slot, když jsou kandidáti dva
    Void   xEnumerateAmvpSlotAtPu(TComDataCU* cu, UInt absPuPartIdx, UInt partIdx, UInt partAddrRel, RefPicList refList, Bool requireAmvpCand);
    // Uloží intra blok do lock, aby druhý prùchod nezvolil jiný režim
    Void   xSnapIntraPuFromCu(TComDataCU* cu, UInt absPartIdx, UInt depth);
    // Projde snímek a uloží všechny intra bloky 
    Void   xSnapIntraPuFromPicture(TComPic* pcPic);
    // Do listu zapíše složené (v lock) inter èásti zpìt do CU
    Void   xApplyInterPuAtLeaf(TComDataCU* cu, UInt treeAbsPartIdx);
    // Zapíše uložený (v lock) intra režim do stromu, vèetnì potomkù
    Void   xApplyIntraPuLockRec(TComDataCU* cu, UInt absPartIdx, UInt depth);
    // Zapíše uložené (v lock) inter bloky do stromu
    Void   xApplyInterPuLockRec(TComDataCU* cu, UInt absPartIdx, UInt depth);
    // Cílová délka zprávy pro GOP
    std::size_t xPayloadBitsForGop(std::size_t numSlots) const;
};

//! \}

#endif // __METHOD3ASAMVP__
