#include "dumper.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

struct RecvTable;

struct RecvProp {
  const char *m_pVarName;
  int m_RecvType;
  int m_Flags;
  int m_StringBufferSize;
  bool m_bInsideArray;
  const void *m_pExtraData;
  RecvProp *m_pArrayProp;
  void *m_ArrayLengthProxy;
  void *m_ProxyFn;
  void *m_DataTableProxyFn;
  RecvTable *m_pDataTable;
  int m_Offset;
  int m_ElementStride;
  int m_nElements;
  const char *m_pParentArrayPropName;
};

struct RecvTable {
  RecvProp *m_pProps;
  int m_nProps;
  void *m_pDecoder;
  const char *m_pNetTableName;
  bool m_bInitialized;
  bool m_bInMainList;
};

struct ClientClass {
  void *m_pCreateFn;
  void *m_pCreateEventFn;
  const char *m_pNetworkName;
  RecvTable *m_pRecvTable;
  ClientClass *m_pNext;
  int m_ClassID;
};

using GetAllClassesFn = ClientClass *(*)(void *);

template <typename T> inline T get_vfunc(void *obj, int index) {
  void **vtable = *reinterpret_cast<void ***>(obj);
  return reinterpret_cast<T>(vtable[index]);
}

struct DumpEntry {
  std::string table;
  std::string prop;
  uintptr_t offset;
};

std::string make_key(const char *table_name, const char *prop_name) {
  std::string key(table_name ? table_name : "");
  key.push_back('\x1F');
  key.append(prop_name ? prop_name : "");
  return key;
}

void walk_recv_table(const char *table_alias, const RecvTable *table,
                     uintptr_t base_offset, int depth,
                     std::unordered_set<const RecvTable *> &path,
                     std::unordered_map<std::string, uintptr_t> &netvars) {
  if (!table || depth > 32 || !table->m_pProps || table->m_nProps <= 0)
    return;
  if (path.find(table) != path.end())
    return;

  path.insert(table);

  for (int i = 0; i < table->m_nProps; ++i) {
    const RecvProp &prop = table->m_pProps[i];
    const char *prop_name = prop.m_pVarName;
    if (!prop_name || !prop_name[0])
      continue;
    if (prop_name[0] >= '0' && prop_name[0] <= '9')
      continue;

    const uintptr_t full_offset =
        base_offset + static_cast<uintptr_t>(prop.m_Offset);
    std::string key = make_key(table_alias, prop_name);
    netvars[key] = full_offset;

    if (!prop.m_pDataTable || !prop.m_pDataTable->m_pProps ||
        prop.m_pDataTable->m_nProps <= 0)
      continue;

    walk_recv_table(table_alias, prop.m_pDataTable, full_offset, depth + 1,
                    path, netvars);

    if (prop.m_pDataTable->m_pNetTableName &&
        prop.m_pDataTable->m_pNetTableName[0]) {
      walk_recv_table(prop.m_pDataTable->m_pNetTableName, prop.m_pDataTable,
                      full_offset, depth + 1, path, netvars);
    }
  }

  path.erase(table);
}

} // namespace

namespace NetvarManager {

bool DumpNetvars(void *client_dll, const char *path) {
  if (!client_dll) {
    fprintf(stderr, "[netvar_dumper] client dll is null\n");
    return false;
  }
  if (!path || !path[0]) {
    return false;
  }

  auto get_all_classes = get_vfunc<GetAllClassesFn>(client_dll, 8);
  if (!get_all_classes) {
    fprintf(stderr, "[netvar_dumper] GetAllClasses vfunc missing\n");
    return false;
  }

  ClientClass *cc = get_all_classes(client_dll);
  if (!cc) {
    fprintf(stderr, "[netvar_dumper] GetAllClasses returned null\n");
    return false;
  }

  std::unordered_map<std::string, uintptr_t> netvars;
  int class_count = 0;
  for (; cc && class_count < 4096; cc = cc->m_pNext, ++class_count) {
    if (!cc->m_pRecvTable || !cc->m_pRecvTable->m_pNetTableName ||
        !cc->m_pRecvTable->m_pNetTableName[0]) {
      continue;
    }

    std::unordered_set<const RecvTable *> path_set;
    walk_recv_table(cc->m_pRecvTable->m_pNetTableName, cc->m_pRecvTable, 0, 0,
                    path_set, netvars);
  }

  if (class_count == 0) {
    fprintf(stderr, "[netvar_dumper] No classes found\n");
    return false;
  }

  std::vector<DumpEntry> rows;
  rows.reserve(netvars.size());

  for (const auto &kv : netvars) {
    const std::string &key = kv.first;
    const size_t sep = key.find('\x1F');

    DumpEntry row;
    if (sep == std::string::npos) {
      row.table = key;
    } else {
      row.table = key.substr(0, sep);
      row.prop = key.substr(sep + 1);
    }
    row.offset = kv.second;
    rows.push_back(std::move(row));
  }

  std::sort(rows.begin(), rows.end(),
            [](const DumpEntry &a, const DumpEntry &b) {
              if (a.table != b.table)
                return a.table < b.table;
              if (a.prop != b.prop)
                return a.prop < b.prop;
              return a.offset < b.offset;
            });

  FILE *f = std::fopen(path, "w");
  if (!f) {
    fprintf(stderr, "[netvar_dumper] fopen(%s) failed: %s\n", path,
            std::strerror(errno));
    return false;
  }

  std::fprintf(f, "#pragma once\n\n");
  std::fprintf(f, "#include <cstdint>\n\n");
  std::fprintf(f, "namespace netvars {\n");

  std::string current_table = "";
  for (const DumpEntry &row : rows) {
    if (row.table != current_table) {
      if (!current_table.empty()) {
        std::fprintf(f, "\t}\n");
      }
      current_table = row.table;
      std::fprintf(f, "\tnamespace %s {\n", current_table.c_str());
    }

    std::fprintf(f, "\t\tinline constexpr uintptr_t %s = 0x%lX;\n",
                 row.prop.c_str(), static_cast<unsigned long>(row.offset));
  }

  if (!current_table.empty()) {
    std::fprintf(f, "\t}\n");
  }

  std::fprintf(f, "}\n");
  std::fclose(f);

  fprintf(stderr, "[netvar_dumper] success: dumped %zu entries to %s\n",
          rows.size(), path);
  return true;
}

} // namespace NetvarManager
