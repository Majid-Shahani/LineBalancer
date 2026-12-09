import { useMemo, useState, useCallback } from 'react';
import { LineContext } from './LineContext.js';
import { SAMPLE_LINE_MODEL } from '../schema/presets.js';
import { normalizeModel, normalizeRequirement } from '../utils/serializer.js';
import { validateModel } from '../validation/validateModel.js';

export function LineProvider({ children }) {
  const [model, setModelState] = useState(() =>
    normalizeModel(SAMPLE_LINE_MODEL)
  );
  const [activeStage, setActiveStage] = useState('recipe'); // 'recipe' | 'layout' | 'run'
  const [selectedRecipeEntity, setSelectedRecipeEntity] = useState(null); // { type: 'item' | 'op', id, kind? }
  const [isValidationOpen, setIsValidationOpen] = useState(false);
  const [isJsonDrawerOpen, setIsJsonDrawerOpen] = useState(false);
  const [simulationReport, setSimulationReport] = useState(null);

  const setModel = useCallback((updater) => {
    setModelState((prev) => {
      const next = typeof updater === 'function' ? updater(prev) : updater;
      return normalizeModel(next);
    });
  }, []);

  /**
   * Replaces the model without stripping unknown keys or coercing types,
   * used by JSON Import and JSON Drawer edits so validation surfaces exact issues.
   */
  const setModelRaw = useCallback((rawDoc) => {
    setModelState(rawDoc);
  }, []);

  const validation = useMemo(() => validateModel(model), [model]);

  // --- ITEM ACTIONS ---
  const addItem = useCallback(
    (id, tags = []) => {
      const trimmedId = String(id || '').trim();
      if (!trimmedId) return { ok: false, error: 'Item ID cannot be empty.' };
      const existingItems = Array.isArray(model?.items) ? model.items : [];
      if (existingItems.some((i) => i.id === trimmedId)) {
        return { ok: false, error: `Item "${trimmedId}" already exists.` };
      }
      const cleanTags = Array.from(
        new Set(tags.map((t) => String(t).trim()).filter(Boolean))
      );
      setModel((prev) => ({
        ...prev,
        items: [
          ...(Array.isArray(prev?.items) ? prev.items : []),
          cleanTags.length > 0
            ? { id: trimmedId, tags: cleanTags }
            : { id: trimmedId },
        ],
      }));
      return { ok: true };
    },
    [model, setModel]
  );

  const updateItem = useCallback(
    (originalId, updatedItem) => {
      const newId = String(updatedItem.id || '').trim();
      if (!newId) return { ok: false, error: 'Item ID cannot be empty.' };
      const existingItems = Array.isArray(model?.items) ? model.items : [];
      if (newId !== originalId && existingItems.some((i) => i.id === newId)) {
        return { ok: false, error: `Item "${newId}" already exists.` };
      }
      const cleanTags = Array.from(
        new Set(
          (updatedItem.tags || []).map((t) => String(t).trim()).filter(Boolean)
        )
      );

      setModel((prev) => {
        const safePrev = normalizeModel(prev);
        const nextItems = safePrev.items.map((item) =>
          item.id === originalId
            ? cleanTags.length > 0
              ? { id: newId, tags: cleanTags }
              : { id: newId }
            : item
        );

        // Cascade rename & tag cleanup if itemId or tags changed
        const renameReq = (req) => {
          if (!req || req.itemId !== originalId) return req;
          const validTags = (req.tags || []).filter((t) =>
            cleanTags.includes(t)
          );
          return normalizeRequirement({ itemId: newId, tags: validTags });
        };

        return {
          ...safePrev,
          items: nextItems,
          operations: {
            transform: safePrev.operations.transform.map((op) => {
              const updated = {
                ...op,
                needs: renameReq(op.needs),
                output: op.output === originalId ? newId : op.output,
              };
              if (Array.isArray(op.consumes) && op.consumes.length > 0) {
                updated.consumes = op.consumes.map(renameReq);
              }
              return updated;
            }),
            tag: safePrev.operations.tag.map((op) => ({
              ...op,
              needs: renameReq(op.needs),
              adds:
                op.needs?.itemId === originalId
                  ? (op.adds || []).filter((t) => cleanTags.includes(t))
                  : op.adds,
            })),
            attach: safePrev.operations.attach.map((op) => ({
              ...op,
              needs: renameReq(op.needs),
              consumes: op.consumes.map(renameReq),
              adds:
                op.needs?.itemId === originalId
                  ? (op.adds || []).filter((t) => cleanTags.includes(t))
                  : op.adds,
            })),
          },
          nodes: {
            ...safePrev.nodes,
            source: safePrev.nodes.source.map((s) =>
              s.itemId === originalId ? { ...s, itemId: newId } : s
            ),
            sink: safePrev.nodes.sink.map((sk) => ({
              ...sk,
              needs: renameReq(sk.needs),
            })),
          },
        };
      });
      return { ok: true };
    },
    [model, setModel]
  );

  const deleteItem = useCallback(
    (itemId) => {
      setModel((prev) => {
        const safePrev = normalizeModel(prev);
        return {
          ...safePrev,
          items: safePrev.items.filter((i) => i.id !== itemId),
        };
      });
      if (
        selectedRecipeEntity?.type === 'item' &&
        selectedRecipeEntity?.id === itemId
      ) {
        setSelectedRecipeEntity(null);
      }
    },
    [selectedRecipeEntity, setModel]
  );

  // --- OPERATION ACTIONS ---
  const getAllOperationIds = useCallback((opsObj) => {
    const ids = new Set();
    for (const kind of ['transform', 'tag', 'attach']) {
      for (const op of opsObj?.[kind] || []) {
        ids.add(op.id);
      }
    }
    return ids;
  }, []);

  const saveOperation = useCallback(
    (kind, opData, originalId = null, originalKind = null) => {
      const trimmedId = String(opData.id || '').trim();
      if (!trimmedId) {
        return { ok: false, error: 'Operation ID is required.' };
      }

      // Check shared namespace across all three operation kinds
      const allIds = getAllOperationIds(model?.operations);
      if (trimmedId !== originalId && allIds.has(trimmedId)) {
        return {
          ok: false,
          error: `Operation ID "${trimmedId}" is already used (operations share a single ID namespace).`,
        };
      }

      setModel((prev) => {
        const safePrev = normalizeModel(prev);
        const nextOps = {
          transform: [...safePrev.operations.transform],
          tag: [...safePrev.operations.tag],
          attach: [...safePrev.operations.attach],
        };

        if (originalId && originalKind) {
          if (originalKind === kind) {
            nextOps[kind] = nextOps[kind].map((op) =>
              op.id === originalId ? opData : op
            );
          } else {
            nextOps[originalKind] = nextOps[originalKind].filter(
              (op) => op.id !== originalId
            );
            nextOps[kind] = [...nextOps[kind], opData];
          }
        } else {
          nextOps[kind] = [...nextOps[kind], opData];
        }

        // Cascade operation ID rename to stations (Spec v2 uses `ops` only)
        const nextStations =
          originalId && originalId !== trimmedId
            ? safePrev.nodes.station.map((st) => ({
                ...st,
                ops: (st.ops || []).map((entry) =>
                  entry.opId === originalId
                    ? { ...entry, opId: trimmedId }
                    : entry
                ),
              }))
            : safePrev.nodes.station;

        return {
          ...safePrev,
          operations: nextOps,
          nodes: {
            ...safePrev.nodes,
            station: nextStations,
          },
        };
      });

      return { ok: true };
    },
    [getAllOperationIds, model, setModel]
  );

  const deleteOperation = useCallback(
    (kind, opId) => {
      setModel((prev) => {
        const safePrev = normalizeModel(prev);
        return {
          ...safePrev,
          operations: {
            ...safePrev.operations,
            [kind]: safePrev.operations[kind].filter((op) => op.id !== opId),
          },
        };
      });
      if (
        selectedRecipeEntity?.type === 'op' &&
        selectedRecipeEntity?.id === opId
      ) {
        setSelectedRecipeEntity(null);
      }
    },
    [selectedRecipeEntity, setModel]
  );

  // --- RUN SETTINGS (Spec v2) ---
  const updateRunConfig = useCallback(
    (patch) => {
      setModel((prev) => {
        const safePrev = normalizeModel(prev);
        return {
          ...safePrev,
          run: {
            ...safePrev.run,
            ...patch,
          },
        };
      });
    },
    [setModel]
  );

  const value = useMemo(
    () => ({
      model,
      setModel,
      setModelRaw,
      validation,
      activeStage,
      setActiveStage,
      selectedRecipeEntity,
      setSelectedRecipeEntity,
      isValidationOpen,
      setIsValidationOpen,
      isJsonDrawerOpen,
      setIsJsonDrawerOpen,
      simulationReport,
      setSimulationReport,
      addItem,
      updateItem,
      deleteItem,
      saveOperation,
      deleteOperation,
      updateRunConfig,
    }),
    [
      model,
      setModel,
      setModelRaw,
      validation,
      activeStage,
      selectedRecipeEntity,
      isValidationOpen,
      isJsonDrawerOpen,
      simulationReport,
      addItem,
      updateItem,
      deleteItem,
      saveOperation,
      deleteOperation,
      updateRunConfig,
    ]
  );

  return <LineContext.Provider value={value}>{children}</LineContext.Provider>;
}
