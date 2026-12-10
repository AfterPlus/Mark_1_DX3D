#include "PhysicsWorld.h"
#include <unordered_set>

namespace Physics
{

PhysicsWorld::PhysicsWorld() :
	_islandCount( 0 ),
	_nextListenerId( 1 ),
	_gravity( 0.0f, -9.8f, 0.0f ),      // A12 defaults
	_defaultLinearDamp( 0.1f ),
	_defaultAngularDamp( 0.1f ),
	_margin( 0.1f ),
	_fixedDt( 1.0f / 60.0f ),
	_accumulator( 0.0f ),
	_maxSteps( 8 )
{
}

PhysicsWorld::~PhysicsWorld()
{
	for ( auto& entry : _pairs ) delete entry.second;
	_pairs.clear();
	for ( WorldBody* wb : _bodies ) delete wb;
	_bodies.clear();
}

#pragma region Bodies
int PhysicsWorld::AddBody( const std::shared_ptr<RigidBody>& body, uint32_t layer, uint32_t mask, void* userData )
{
	WorldBody* wb = new WorldBody;
	wb->body = body;
	wb->layer = layer;
	wb->mask = mask;
	wb->userData = userData;
	wb->id = (int)_bodies.size();
	body->CalculateDerivedData();
	_bodies.push_back( wb );
	return wb->id;
}

void PhysicsWorld::RemoveBody( int bodyId )
{
	if ( bodyId < 0 || bodyId >= (int)_bodies.size() || !_bodies[bodyId] ) return;
	WorldBody* wb = _bodies[bodyId];

	while ( !wb->pairs.empty() )
		DestroyPair( wb->pairs.back() );

	for ( BodyShape& s : wb->shapes )
	{
		if ( s.proxy >= 0 )
		{
			_broadphase.DestroyProxy( s.proxy );
			_proxyData[s.proxy] = { -1, -1 };
		}
	}

	delete wb;
	_bodies[bodyId] = nullptr;
}

RigidBody* PhysicsWorld::GetBody( int bodyId ) const
{
	if ( bodyId < 0 || bodyId >= (int)_bodies.size() || !_bodies[bodyId] ) return nullptr;
	return _bodies[bodyId]->body.get();
}

void* PhysicsWorld::GetBodyUserData( int bodyId ) const
{
	if ( bodyId < 0 || bodyId >= (int)_bodies.size() || !_bodies[bodyId] ) return nullptr;
	return _bodies[bodyId]->userData;
}

int PhysicsWorld::AddShape( int bodyId, const std::shared_ptr<Shape>& shape, const Xform& local, bool updateMass )
{
	if ( bodyId < 0 || bodyId >= (int)_bodies.size() || !_bodies[bodyId] ) return -1;
	WorldBody* wb = _bodies[bodyId];

	BodyShape s;
	s.shape = shape;
	s.local = local;
	wb->shapes.push_back( s );
	int index = (int)wb->shapes.size() - 1;

	BodyShape& added = wb->shapes[index];
	added.aabb = shape->GetAABB( wb->ShapeXform( index ) );
	added.proxy = _broadphase.CreateProxy( added.aabb, nullptr, _margin );
	if ( (int)_proxyData.size() <= added.proxy ) _proxyData.resize( added.proxy + 1, { -1, -1 } );
	_proxyData[added.proxy] = { bodyId, index };

	if ( updateMass && wb->body->IsDynamic() )
		UpdateMassProperties( bodyId );

	wb->body->SetActive( true );
	return index;
}

void PhysicsWorld::UpdateMassProperties( int bodyId )
{
	WorldBody* wb = _bodies[bodyId];
	RigidBody& body = *wb->body;
	float mass = body.GetMass();
	float totalVolume = 0.0f;

	for ( const BodyShape& s : wb->shapes ) totalVolume += s.shape->GetVolume();
	if ( totalVolume <= 0.0f || mass <= 0.0f ) return;

	// Centre of mass: mass-weighted shape origins (each shape's origin is taken as its own COM).
	v3df com;
	for ( const BodyShape& s : wb->shapes )
	{
		float share = mass * s.shape->GetVolume() / totalVolume;
		com.AddScaledVector( s.local.origin, share / mass );
	}

	// Inertia: rotate each shape's principal inertia into body space, plus the parallel-axis term.
	Basis inertia = Basis::Diagonal( v3df( 0.0f, 0.0f, 0.0f ) );
	for ( const BodyShape& s : wb->shapes )
	{
		float shapeMass = mass * s.shape->GetVolume() / totalVolume;
		const Basis& r = s.local.basis;
		inertia = inertia + r * Basis::Diagonal( s.shape->GetMomentOfInertia( shapeMass ) ) * r.Transposed();
		v3df d = s.local.origin - com;
		Basis parallel = Basis::Diagonal( v3df( d.dot( d ), d.dot( d ), d.dot( d ) ) ) + Basis::Outer( d, d ) * -1.0f;
		inertia = inertia + parallel * shapeMass;
	}

	body.SetCenterOfMassLocal( com );
	body.SetInertiaTensor( Matrix3( inertia.m[0][0], inertia.m[0][1], inertia.m[0][2],
									inertia.m[1][0], inertia.m[1][1], inertia.m[1][2],
									inertia.m[2][0], inertia.m[2][1], inertia.m[2][2] ) );
}

void PhysicsWorld::BodyMoved( int bodyId )
{
	if ( bodyId < 0 || bodyId >= (int)_bodies.size() || !_bodies[bodyId] ) return;
	WorldBody& wb = *_bodies[bodyId];
	wb.body->CalculateDerivedData();
	UpdateShapeAABBs( wb, 0.0f );
	for ( BodyShape& s : wb.shapes ) _broadphase.MoveProxy( s.proxy, s.aabb, _margin );
	WakeUp( bodyId );
}

void PhysicsWorld::WakeUp( int bodyId )
{
	RigidBody* body = GetBody( bodyId );
	if ( body && body->IsDynamic() ) body->SetActive( true );
}

int PhysicsWorld::GetAwakeBodyCount() const
{
	int count = 0;
	for ( WorldBody* wb : _bodies )
		if ( wb && wb->body->IsDynamic() && wb->body->GetActive() ) count++;
	return count;
}
#pragma endregion

#pragma region Stepping
int PhysicsWorld::AddStepListener( const std::function<void( float )>& listener )
{
	_listeners.push_back( { _nextListenerId, listener } );
	return _nextListenerId++;
}

void PhysicsWorld::RemoveStepListener( int id )
{
	for ( size_t i = 0; i < _listeners.size(); i++ )
	{
		if ( _listeners[i].first == id )
		{
			_listeners.erase( _listeners.begin() + i );
			return;
		}
	}
}

int PhysicsWorld::Update( float frameDt )
{
	_accumulator += frameDt;

	// Spiral-of-death guard: never owe more than max steps.
	float maxOwed = _fixedDt * (float)_maxSteps;
	if ( _accumulator > maxOwed ) _accumulator = maxOwed;

	int steps = 0;
	while ( _accumulator >= _fixedDt && steps < _maxSteps )
	{
		Step( _fixedDt );
		_accumulator -= _fixedDt;
		steps++;
	}
	return steps;
}

static bool IsAwakeDynamic( const RigidBody& b ) { return b.IsDynamic() && b.GetActive(); }
static bool IsMoving( const RigidBody& b ) { return IsAwakeDynamic( b ) || b.GetMode() == BodyMode::Kinematic; }

void PhysicsWorld::Step( float dt )
{
	// Vehicles and other per-step logic.
	for ( auto& listener : _listeners ) listener.second( dt );

	// A4: forces -> velocity, before contacts.
	for ( WorldBody* wb : _bodies )
	{
		if ( !wb ) continue;
		if ( IsMoving( *wb->body ) )
			wb->body->IntegrateForces( dt, _gravity, _defaultLinearDamp, _defaultAngularDamp );
	}

	// A5: broadphase.
	UpdateBroadphase( dt );

	// A5/A6/A10: narrow phase for every pair with something awake in it.
	for ( auto& entry : _pairs )
	{
		BodyPair* pair = entry.second;
		if ( !IsMoving( *pair->GetA()->body ) && !IsMoving( *pair->GetB()->body ) ) continue;
		pair->Setup( dt, _settings );
	}

	// A11: islands (this also wakes sleeping bodies touched by awake ones).
	BuildIslands();

	// A7: pre-solve every island, then iterate.
	for ( int island = 0; island < _islandCount; island++ )
	{
		std::vector<BodyPair*>& pairs = _islandPairs[island];
		size_t keep = 0;
		for ( size_t i = 0; i < pairs.size(); i++ )
			if ( pairs[i]->PreSolve( dt, _settings ) ) pairs[keep++] = pairs[i];
		pairs.resize( keep );
	}

	for ( int island = 0; island < _islandCount; island++ )
	{
		std::vector<BodyPair*>& pairs = _islandPairs[island];
		for ( int iteration = 0; iteration < _settings.iterations; iteration++ )
			for ( BodyPair* pair : pairs )
				pair->Solve( dt, _settings );
	}

	// A9: velocity -> transform.
	for ( WorldBody* wb : _bodies )
	{
		if ( !wb ) continue;
		if ( IsMoving( *wb->body ) )
			wb->body->IntegrateVelocities( dt );
	}

	// A11: an island sleeps only if every body in it is ready.
	for ( int island = 0; island < _islandCount; island++ )
	{
		bool allReady = true;
		for ( WorldBody* wb : _islands[island] )
			if ( !wb->body->SleepTest( dt ) ) allReady = false;
		if ( allReady )
			for ( WorldBody* wb : _islands[island] ) wb->body->SetActive( false );
	}
}

void PhysicsWorld::UpdateShapeAABBs( WorldBody& wb, float dt )
{
	RigidBody& body = *wb.body;
	for ( size_t i = 0; i < wb.shapes.size(); i++ )
	{
		BodyShape& s = wb.shapes[i];
		s.aabb = s.shape->GetAABB( wb.ShapeXform( (int)i ) );
		// A4: a CCD body's box is stretched along its motion so the broadphase sees what it may hit.
		if ( body.GetContinuousCollisionDetection() && dt > 0.0f )
			s.aabb = s.aabb.Expanded( body.GetVelocity() * dt );
	}
}

uint64_t PhysicsWorld::PairKey( int proxyA, int proxyB )
{
	if ( proxyA > proxyB ) std::swap( proxyA, proxyB );
	return ( (uint64_t)(uint32_t)proxyA << 32 ) | (uint32_t)proxyB;
}

void PhysicsWorld::CreatePairIfNeeded( int proxyA, int proxyB )
{
	if ( proxyA == proxyB ) return;
	const ProxyData& da = _proxyData[proxyA];
	const ProxyData& db = _proxyData[proxyB];
	if ( da.body < 0 || db.body < 0 || da.body == db.body ) return;

	WorldBody* a = _bodies[da.body];
	WorldBody* b = _bodies[db.body];
	if ( !a->body->IsDynamic() && !b->body->IsDynamic() ) return;
	if ( !( a->layer & b->mask ) && !( b->layer & a->mask ) ) return;

	uint64_t key = PairKey( proxyA, proxyB );
	if ( _pairs.find( key ) != _pairs.end() ) return;

	// A is the lower proxy, for a stable order.
	if ( proxyA > proxyB ) { std::swap( a, b ); std::swap( proxyA, proxyB ); }
	BodyPair* pair = new BodyPair( a, _proxyData[proxyA].shape, b, _proxyData[proxyB].shape );
	_pairs[key] = pair;
	a->pairs.push_back( pair );
	b->pairs.push_back( pair );
}

void PhysicsWorld::DestroyPair( BodyPair* pair )
{
	WorldBody* bodies[2] = { pair->GetA(), pair->GetB() };
	for ( WorldBody* wb : bodies )
	{
		auto it = std::find( wb->pairs.begin(), wb->pairs.end(), pair );
		if ( it != wb->pairs.end() ) wb->pairs.erase( it );
	}
	_pairs.erase( PairKey( pair->GetA()->shapes[pair->GetShapeA()].proxy, pair->GetB()->shapes[pair->GetShapeB()].proxy ) );
	delete pair;
}

void PhysicsWorld::UpdateBroadphase( float dt )
{
	// Move the proxies of everything that moves (cheap: a proxy only re-inserts when it leaves its fat box).
	for ( WorldBody* wb : _bodies )
	{
		if ( !wb || !IsMoving( *wb->body ) ) continue;
		UpdateShapeAABBs( *wb, dt );
		for ( BodyShape& s : wb->shapes ) _broadphase.MoveProxy( s.proxy, s.aabb, _margin );
	}

	// New overlaps of moving bodies.
	for ( WorldBody* wb : _bodies )
	{
		if ( !wb || !IsMoving( *wb->body ) ) continue;
		for ( BodyShape& s : wb->shapes )
		{
			int proxy = s.proxy;
			_broadphase.Query( _broadphase.GetFatAABB( proxy ), [&]( int other ) { CreatePairIfNeeded( proxy, other ); return true; } );
		}
	}

	// Pairs whose boxes stopped overlapping are destroyed (their warm-start data goes with them).
	std::vector<BodyPair*> dead;
	for ( auto& entry : _pairs )
	{
		BodyPair* pair = entry.second;
		int pa = pair->GetA()->shapes[pair->GetShapeA()].proxy;
		int pb = pair->GetB()->shapes[pair->GetShapeB()].proxy;
		if ( !_broadphase.GetFatAABB( pa ).Intersects( _broadphase.GetFatAABB( pb ) ) )
			dead.push_back( pair );
	}
	for ( BodyPair* pair : dead ) DestroyPair( pair );
}

// Depth-first search over awake dynamic bodies joined by touching pairs. Static and kinematic bodies do not join
// islands (so 1000 boxes on one floor are 1000 islands). A sleeping body touched by an awake one wakes up.
void PhysicsWorld::BuildIslands()
{
	for ( WorldBody* wb : _bodies ) if ( wb ) wb->island = -1;

	_islandCount = 0;
	std::unordered_set<BodyPair*> added;
	std::vector<WorldBody*> stack;

	for ( WorldBody* seed : _bodies )
	{
		if ( !seed || seed->island >= 0 || !IsAwakeDynamic( *seed->body ) ) continue;

		if ( (int)_islands.size() <= _islandCount ) { _islands.emplace_back(); _islandPairs.emplace_back(); }
		std::vector<WorldBody*>& members = _islands[_islandCount];
		std::vector<BodyPair*>& pairs = _islandPairs[_islandCount];
		members.clear();
		pairs.clear();

		seed->island = _islandCount;
		stack.clear();
		stack.push_back( seed );

		while ( !stack.empty() )
		{
			WorldBody* wb = stack.back();
			stack.pop_back();
			members.push_back( wb );

			for ( BodyPair* pair : wb->pairs )
			{
				if ( !pair->IsColliding() ) continue;
				if ( added.insert( pair ).second ) pairs.push_back( pair );

				WorldBody* other = pair->GetA() == wb ? pair->GetB() : pair->GetA();
				RigidBody& ob = *other->body;
				if ( !ob.IsDynamic() || other->island >= 0 ) continue;
				if ( !ob.GetActive() ) ob.SetActive( true );     // wakeup_neighbours
				other->island = _islandCount;
				stack.push_back( other );
			}
		}
		_islandCount++;
	}
}
#pragma endregion

#pragma region Queries
bool PhysicsWorld::RayCast( const v3df& from, const v3df& direction, float maxDistance, RayHit& hit, int excludeBody, uint32_t mask ) const
{
	v3df dir = direction.normalize();
	float best = maxDistance;
	bool found = false;

	_broadphase.RayQuery( from, dir, maxDistance, [&]( int proxy )
	{
		const ProxyData& data = _proxyData[proxy];
		if ( data.body < 0 || data.body == excludeBody ) return true;
		const WorldBody* wb = _bodies[data.body];
		if ( !( wb->layer & mask ) ) return true;

		Xform xf = wb->ShapeXform( data.shape );
		float distance;
		v3df normal;
		if ( wb->shapes[data.shape].shape->IntersectRay( xf.XfInv( from ), xf.basis.XformInv( dir ), best, distance, normal ) && distance <= best )
		{
			best = distance;
			found = true;
			hit.distance = distance;
			hit.position = from + dir * distance;
			hit.normal = xf.basis.Xform( normal ).normalize();
			hit.bodyId = data.body;
			hit.shapeIndex = data.shape;
			hit.body = wb->body.get();
			hit.material = wb->body->GetMaterial();
		}
		return true;
	} );

	return found;
}

void PhysicsWorld::QueryAABB( const AABB& box, const std::function<bool( int, int )>& callback ) const
{
	_broadphase.Query( box, [&]( int proxy )
	{
		const ProxyData& data = _proxyData[proxy];
		if ( data.body < 0 ) return true;
		if ( !_bodies[data.body]->shapes[data.shape].aabb.Intersects( box ) ) return true;
		return callback( data.body, data.shape );
	} );
}

void PhysicsWorld::GetDebugContacts( std::vector<DebugContact>& out ) const
{
	out.clear();
	for ( const auto& entry : _pairs )
	{
		const BodyPair* pair = entry.second;
		for ( int i = 0; i < pair->GetContactCount(); i++ )
		{
			const ContactPoint& c = pair->GetContact( i );
			DebugContact d;
			d.pointA = pair->GetContactWorldA( i );
			d.pointB = pair->GetContactWorldB( i );
			d.normal = c.normal;
			d.depth = c.depth;
			d.normalImpulse = c.accNormalImpulse;
			out.push_back( d );
		}
	}
}
#pragma endregion

}
