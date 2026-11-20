#pragma once
#include <SimpleMath.h>

namespace HEIN
{
	enum class HudVisibilityMode
	{
		Always = 0,
		ActiveViewerOnly = 1
	};

	class IGizmoEditable
	{
	public:
		virtual ~IGizmoEditable() = default;

		virtual bool Is2DGizmo() const { return false; }

		virtual void DrawGizmo(
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			int operation,
			int mode
		) = 0;
	};
}
