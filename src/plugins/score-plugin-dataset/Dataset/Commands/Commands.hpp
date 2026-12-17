#pragma once
#include <score/command/PropertyCommand.hpp>

#include <Dataset/Commands/CommandFactory.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Serialization.hpp>

PROPERTY_COMMAND_T(Dataset, SetSource, ProcessModel::p_source, "Set data file")
PROPERTY_COMMAND_T(Dataset, SetRecipe, ProcessModel::p_recipe, "Set import settings")
PROPERTY_COMMAND_T(Dataset, SetStorage, ProcessModel::p_storage, "Set data storage")
PROPERTY_COMMAND_T(Dataset, SetTiming, ProcessModel::p_timing, "Set data timing")
PROPERTY_COMMAND_T(
    Dataset, SetInterpolation, ProcessModel::p_interpolation, "Set interpolation")
PROPERTY_COMMAND_T(Dataset, SetMissing, ProcessModel::p_missing, "Set missing values")
PROPERTY_COMMAND_T(
    Dataset, SetSelectedColumns, ProcessModel::p_selectedColumns, "Select columns")
PROPERTY_COMMAND_T(Dataset, SetRowOutput, ProcessModel::p_rowOutput, "Set row output")
PROPERTY_COMMAND_T(Dataset, SetRange, ProcessModel::p_range, "Set row range")
PROPERTY_COMMAND_T(
    Dataset, SetMaxEventsPerTick, ProcessModel::p_maxEventsPerTick,
    "Set maximum events per tick")

SCORE_COMMAND_DECL_T(Dataset::SetSource)
SCORE_COMMAND_DECL_T(Dataset::SetRecipe)
SCORE_COMMAND_DECL_T(Dataset::SetStorage)
SCORE_COMMAND_DECL_T(Dataset::SetTiming)
SCORE_COMMAND_DECL_T(Dataset::SetInterpolation)
SCORE_COMMAND_DECL_T(Dataset::SetMissing)
SCORE_COMMAND_DECL_T(Dataset::SetSelectedColumns)
SCORE_COMMAND_DECL_T(Dataset::SetRowOutput)
SCORE_COMMAND_DECL_T(Dataset::SetRange)
SCORE_COMMAND_DECL_T(Dataset::SetMaxEventsPerTick)
