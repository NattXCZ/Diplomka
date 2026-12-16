/** \file     DataHidingManager.cpp
    \brief    Singleton factory a pøístupový bod pro strategie 
*/


#include "DataHidingManager.h"
#include "Method1DCT_DST.h"
#include "Method2AIPM.h"
#include "Method3ASAMVP.h"

#include <cstdio>
#include <cstdlib>

//! \ingroup TLibCommon
//! \{


/// Konstruktor tøídy: inicializuje ukazatel na hodnotu null a stav metody na vypnuto
DataHidingManager::DataHidingManager()
    : m_pStrategy(nullptr)
    , m_methodId(DATA_HIDING_METHOD_DISABLED)
    , m_initialized(false)
{
}

/// Destruktor: volá destroy na uvolnìní pamìti
DataHidingManager::~DataHidingManager()
{
    destroy();
}

/// Vrací referenci na instanci tøídy DataHidingManager (což je singleton)
DataHidingManager& DataHidingManager::getInstance()
{
    static DataHidingManager instance;
    return instance;
}

/// Vytvoøí novou instanci DataHidingStrategy na základì zadaného ID metody
DataHidingStrategy* DataHidingManager::xCreateStrategy(Int methodId)
{
    switch (methodId)
    {
    case DATA_HIDING_METHOD_DISABLED:
        return new NullDataHidingStrategy();

    case DATA_HIDING_METHOD_1DCT_DST:
        return new Method1DCT_DST();

    case DATA_HIDING_METHOD_2A_IPM:
        return new Method2AIPM();

    case DATA_HIDING_METHOD_3A_SAMVP:
        return new Method3ASAMVP();

    case DATA_HIDING_METHOD_MAX:
        fprintf(stderr, "\nData hiding method ID %d is reserved for future extensions (currently unsupported).\n", methodId);
        exit(EXIT_FAILURE);

    default:
        fprintf(stderr, "\nInvalid DataHidingMethod %d (valid range: 0-%d).\n", methodId, DATA_HIDING_METHOD_MAX);
        exit(EXIT_FAILURE);
    }
}

/// Inicializuje DataHidingManager se zadaným ID metody, souborem s daty k ukrytí a výstupním souborem
Void DataHidingManager::initialize(Int methodId, const std::string& payloadFile, const std::string& outputFile)
{
    /// vyèištìní pro pøípad, že je manager již spuštìn
    destroy();

    m_methodId = methodId;
    m_payloadFile = payloadFile;
    m_outputFile = outputFile;
    m_pStrategy = xCreateStrategy(methodId);

	/// konfigurace pro metody
    if (methodId == DATA_HIDING_METHOD_1DCT_DST)
    {
        static_cast<Method1DCT_DST*>(m_pStrategy)->configure(payloadFile, outputFile);
    }
    else if (methodId == DATA_HIDING_METHOD_2A_IPM)
    {
        static_cast<Method2AIPM*>(m_pStrategy)->configure(payloadFile, outputFile);
    }
    else if (methodId == DATA_HIDING_METHOD_3A_SAMVP)
    {
        static_cast<Method3ASAMVP*>(m_pStrategy)->configure(payloadFile, outputFile);
    }

    m_initialized = true;
}

/// Znièí aktuální instanci DataHidingStrategy a resetuje stav managera
Void DataHidingManager::destroy()
{
    if (m_pStrategy != nullptr)
    {
        if (m_methodId == DATA_HIDING_METHOD_1DCT_DST)
        {
            static_cast<Method1DCT_DST*>(m_pStrategy)->flushExtractedData();
        }
        else if (m_methodId == DATA_HIDING_METHOD_2A_IPM)
        {
            static_cast<Method2AIPM*>(m_pStrategy)->flushExtractedData();
        }
        else if (m_methodId == DATA_HIDING_METHOD_3A_SAMVP)
        {
            static_cast<Method3ASAMVP*>(m_pStrategy)->flushExtractedData();
        }

        /// uvolnìní instance strategie
        delete m_pStrategy;
        m_pStrategy = nullptr;
    }

	/// resetování stavu 
    m_methodId = DATA_HIDING_METHOD_DISABLED;
    m_initialized = false;
    m_payloadFile.clear();
    m_outputFile.clear();
}

/// Kontroluje, zda je skrývání dat povoleno (inicializováno a ID metody je vyšší než hodnota pro zakázaný stav)
Bool DataHidingManager::isEnabled() const
{
    return m_initialized && (m_methodId > DATA_HIDING_METHOD_DISABLED);
}

Int DataHidingManager::getMethodId() const
{
    return m_methodId;
}

DataHidingStrategy* DataHidingManager::getStrategy() const
{
    return m_pStrategy;
}

//! \}
