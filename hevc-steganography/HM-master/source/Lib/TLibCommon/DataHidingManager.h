/** \file     DataHidingManager.h
    \brief    Singleton
*/

#ifndef __DATAHIDINGMANAGER__
#define __DATAHIDINGMANAGER__

#include "DataHidingStrategy.h"
#include <string>

//! \ingroup TLibCommon
//! \{
 
// ====================================================================================================================
// Class definition
// ====================================================================================================================

/// Singleton, který vlastní aktivní instanci DataHidingStrategy
/// Manager drží konfiguraci napøíè encoderem a decoderem
class DataHidingManager
{
private:
	DataHidingStrategy* m_pStrategy;    ///< ukazatel na instanci zvolené implementované metody
    Int                 m_methodId;      ///< ID zvolené metody
    Bool                m_initialized;    ///< pøíznak urèující, zda je manager inicializován  (ochrana stavu)
    std::string         m_payloadFile;   ///< cesta k souboru s vkládanými daty
    std::string         m_outputFile;    ///< cesta k výstupnímu souboru

	DataHidingManager();    ///< private konstruktor
	~DataHidingManager();   ///< private destruktor

	DataHidingManager(const DataHidingManager&);    ///< zakazuje kopírování
	DataHidingManager& operator=(const DataHidingManager&); ///< zakazuje pøiøazení

	DataHidingStrategy* xCreateStrategy(Int methodId);  ///< metoda pro vytvoøení instance strategie na základì ID metody

public:
    static DataHidingManager& getInstance();

    Void initialize(Int methodId, const std::string& payloadFile = "", const std::string& outputFile = "");
    Void destroy();

	Bool                isEnabled() const;  ///< kontrola, zda je skrývání dat povoleno
	Int                 getMethodId() const; ///< získání ID zvolené metody
	DataHidingStrategy* getStrategy() const;  ///< získání aktivní metody
};

//! \}

#endif // __DATAHIDINGMANAGER__
