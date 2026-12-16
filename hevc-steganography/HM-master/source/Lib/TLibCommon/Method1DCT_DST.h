/** \file     Method1DCT_DST.h
    \brief    Implementace metody 1A (Chang et al.): DCT/DST-based error-propagation-free data hiding pro HEVC intra snímky
*/

#ifndef __METHOD1DCT_DST__
#define __METHOD1DCT_DST__

#include "DataHidingStrategy.h"

#include <string>
#include <vector>

class TComPic;
class TComTU;
#include "TComDataCU.h"
#include "CommonDef.h"

//! \ingroup TLibCommon
//! \{

/// Délka hlavièky payloadu (v bitech)
static const UInt PAYLOAD_SIZE_HEADER_BITS = 32;

/// Klasifikace PU podle tabulky 2 z èlánku
/// Case urèuje, jaký vzor lze použít bez rizika nežádoucí propagace
enum Method1BlockCase
{
    METHOD1_CASE_INVALID = 0,
    METHOD1_CASE_1 = 1,
    METHOD1_CASE_2 = 2,
    METHOD1_CASE_3 = 3,
    METHOD1_CASE_4 = 4,
    METHOD1_CASE_5 = 5
};

struct Method1EmbedData {
    Int blockCase;
};
struct Method1ExtractData {
    Int blockCase;
};

class Method1DCT_DST : public DataHidingStrategy
{
public:
    Method1DCT_DST();
    virtual ~Method1DCT_DST();

    virtual Int  getMethodId() const;
    virtual Void embedData(DataHidingEmbedContext& context);
    virtual Void extractData(DataHidingExtractContext& context);
    virtual Void processPicture(TComPic* pcPic, Bool isEncoder);

    Void configure(const std::string& payloadFile, const std::string& outputFile);
    Void flushExtractedData();

    /// Klasifikace aktuálního PU do Case 1..5 
    Int classifyBlockCase(TComDataCU* pcCU, UInt uiAbsPartIdx, UInt uiDepth);

private:
    std::vector<Int> m_payloadBits;     ///< bitstream pro embedding (hlavièka + payload)
    UInt             m_payloadIdx;      ///< aktuální index bitu pro embedding
    std::vector<Int> m_extractedBits;   ///< extrahované payload bity
    std::vector<Int> m_headerBits;      ///< doèasný buffer 32b hlavièky
    std::string      m_outputFile;
    Bool             m_isHeaderRead;
    Bool             m_extractionComplete;
    UInt             m_payloadSizeBytes;
    UInt             m_payloadBitsExtracted;

    // Prùchod obrazovou strukturou
    Void xProcessCtu(TComDataCU* pcCU, UInt uiAbsPartIdx, UInt uiDepth, Bool isEncoder);
    Void xProcessLeafCU(TComDataCU* pcCU, UInt uiAbsPartIdx, UInt uiDepth, Bool isEncoder);
    Void xProcessTURecurse(TComTU& rTu, Int blockCase, Bool isEncoder);

    // Payload + extrakce 1 bitu
    Bool xNextPayloadBit(Int& bit);
    Void xLoadPayloadFile(const std::string& payloadFile);

    // Volitelná korekce kvality u 4x4 DST
    Void improveQuality(DataHidingExtractContext& ctx);

    Void xExtractLeadBit(TCoeff* piQCoef, UInt idx);

    // Pomocné funkce - parity
    static Int  xCalcParityT(TCoeff lead, Int h);
    static Bool xIsLeadSlotEligible(TCoeff lead);
    static Bool xIsLeadSlotEligible(TCoeff lead, Int h);
    static UInt xCoeffIdx(UInt width, UInt row, UInt col);
    static Void xEmbedTriple(TCoeff* piQCoef, UInt width, UInt r0, UInt c0, UInt r1, UInt c1, UInt r2, UInt c2, Int h);
    static Void xEmbedPair(TCoeff* piQCoef, UInt width, UInt r0, UInt c0, UInt r1, UInt c1, Int h);
    static Void xEmbedSingle(TCoeff* piQCoef, UInt idx, Int h);

    // Detekce propagace dle módù sousedù.
    static Bool xIsModeInHorizontalRightSet(Int mode);
    static Bool xIsModeInHorizontalUpperRightSet(Int mode);
    static Bool xIsModeInVerticalLowerSet(Int mode);
    static Bool xIsModeInVerticalLowerLeftSet(Int mode);
    static Bool xIsModeInDiagonalLowerRightSet(Int mode);

    static Bool xGetNeighbourLumaIntraMode(const TComDataCU* pcCU, UInt uiRefPartUnitIdx, Int deltaRasterX, Int deltaRasterY, Int& outMode);
    static Bool xEvalHorizontalPropagation(const TComDataCU* pcCU, UInt uiPartRT, UInt uiPartLT, UInt uiPartLB);
    static Bool xEvalVerticalPropagation(const TComDataCU* pcCU, UInt uiPartLB);
    static Bool xEvalDiagonalPropagation(const TComDataCU* pcCU, UInt uiPartRB);
};

//! \}

#endif // __METHOD1DCT_DST__
