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

		// Test whether a 1280x720 reference-canvas click hits this 2D gizmo (or one of its sub-elements).
		virtual bool HitTest2D(float /*refX*/, float /*refY*/) { return false; }

		// Reset any active sub-element selection back to group editing.
		virtual void ClearSubSelection() {}

		virtual void DrawGizmo(
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			int operation,
			int mode
		) = 0;
	};
}
